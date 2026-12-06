"""ส่งออกโมเดล (model.joblib) ไปเป็นไฟล์ C ให้ Gateway รัน AI บนบอร์ดเอง (E7)

  python export_model.py      # -> ../src/gateway/ai_model.h แล้ว build + flash gateway ใหม่

รันทุกครั้งหลัง train.py สคริปต์จะไม่ยอมเขียนไฟล์ถ้า:
  - โมเดลฝึกจากข้อมูลจำลอง
  - feature ใน train.py เปลี่ยนไป (ต้องแก้ features() ใน src/gateway/ai_core.h ให้ตรงก่อน)
  - การให้คะแนนแบบที่บอร์ดทำ (float32) ได้ผลต่างจาก scikit-learn แม้แต่นาทีเดียว

รูปแบบใน flash: ทุก node ของทุกต้นไม้ = feat (uint8, 0xFF = ใบ) + right (uint16) + val (float32)
  node ภายใน: ไปซ้าย (= node ถัดไป) ถ้า x[feat] <= val, ไม่งั้นไป right
    val = float32 ที่มากที่สุดที่ไม่เกิน threshold ของ sklearn -> เทียบแบบ float32 ได้ผลเท่า sklearn ทุกครั้ง
  ใบ: val = ความยาวเส้นทาง + c(n ในใบ) - 1 (ค่าที่ sklearn บวกต่อต้นไม้)
  คะแนน = 2^(-ผลรวมทุกต้น / (จำนวนต้น x c(max_samples))) = -model.score_samples(x)
"""
import os
import sys

import joblib
import numpy as np
import pandas as pd
from sklearn.ensemble._iforest import _average_path_length

from train import BASE, CHANGE, COLS, LEVEL, MIN_MINUTES, MODEL_FILE, features

OUT = os.path.join(BASE, "..", "src", "gateway", "ai_model.h")
# ลำดับที่ ai_core.h สร้าง feature: ถ้า train.py เปลี่ยน ต้องแก้ทั้งสองที่พร้อมกัน
C_COLS = ["t", "t_m", "t_s", "p_s", "tds_s", "t_d", "p_d", "tds_d"]
LEAF = 0xFF


def f32_floor(x):
    """float32 ที่มากที่สุดที่ <= x: (float)v <= ค่านี้ ก็ต่อเมื่อ v <= x (แบบที่ sklearn เทียบ)"""
    f = np.float32(x)
    return f if float(f) <= x else np.nextafter(f, np.float32(-np.inf))


def export(model):
    feat, right, val, root = [], [], [], []
    for i, est in enumerate(model.estimators_):
        t = est.tree_
        root.append(len(feat))
        for n in range(t.node_count):
            if t.children_left[n] == -1:  # ใบ
                feat.append(LEAF)
                right.append(0)
                val.append(np.float32(model._decision_path_lengths[i][n]
                                      + model._average_path_length_per_tree[i][n] - 1.0))
            else:
                if t.children_left[n] != n + 1:
                    raise SystemExit("ลูกซ้ายไม่ได้อยู่ถัดจาก node แม่: รูปแบบต้นไม้ของ sklearn เปลี่ยน")
                feat.append(int(t.feature[n]))
                right.append(int(t.children_right[n]))
                val.append(f32_floor(t.threshold[n]))
    denom = len(model.estimators_) * float(_average_path_length([model.max_samples_])[0])
    return (np.array(feat, np.uint8), np.array(right, np.uint16), np.array(val, np.float32),
            np.array(root, np.uint32), denom)


def c_score(tables, x):
    """ทำแบบเดียวกับ aicore::score() ใน ai_core.h ทุกขั้น"""
    feat, right, val, root, denom = tables
    x = np.asarray(x, np.float64).astype(np.float32)
    depth = 0.0
    for r in root:
        n = int(r)
        while feat[n] != LEAF:
            n = n + 1 if x[feat[n]] <= val[n] else int(r) + int(right[n])
        depth += float(val[n])
    return float(np.float32(2.0 ** (-depth / denom)))


def c_float(v):
    return np.format_float_scientific(np.float32(v), unique=True, trim="-") + "f"


def c_array(ctype, name, values, fmt, per_line=12):
    rows = [", ".join(fmt(v) for v in values[i:i + per_line]) for i in range(0, len(values), per_line)]
    return f"static const {ctype} {name}[{len(values)}] = {{\n  " + ",\n  ".join(rows) + "\n};"


if __name__ == "__main__":
    M = joblib.load(os.path.join(BASE, MODEL_FILE))
    if "fake" in M.get("data", "fake"):
        raise SystemExit(f"{MODEL_FILE} ฝึกจากข้อมูลจำลอง: ห้ามใส่ลงบอร์ด")
    if M["cols"] != C_COLS or COLS != ["t", "p", "tds", "tu"] or LEVEL != ["t"] or CHANGE != ["t", "p", "tds"]:
        raise SystemExit(f"feature เปลี่ยน ({M['cols']}): แก้ features() ใน src/gateway/ai_core.h "
                         "และ C_COLS ในไฟล์นี้ให้ตรงกันก่อน")
    m = M["model"]
    tables = export(m)
    feat, right, val, root, denom = tables

    # 1) ทุกนาทีของข้อมูลปกติ: คะแนนแบบบอร์ดต้องเท่า sklearn
    df = pd.read_csv(os.path.join(BASE, "data", M["data"]), parse_dates=["ts"]).set_index("ts")
    X = features(df)[C_COLS]
    ref = -m.score_samples(X)
    emu = np.array([c_score(tables, r) for r in X.to_numpy()])
    diff = float(np.abs(ref - emu).max())
    flips = int(((ref > M["thr"]) != (emu > M["thr"])).sum())
    print(f"{len(X)} normal minutes: max |sklearn - board| = {diff:.1e}, decisions that differ: {flips}")
    if diff > 1e-5 or flips:
        raise SystemExit("คะแนนแบบบอร์ดไม่ตรงกับ sklearn: ไม่เขียนไฟล์")

    # 2) ชุดทดสอบตัวเองตอนบอร์ดบูต: นาทีปกติกระจายทั้งช่วง + นาทีที่คะแนนสูงสุด + ความผิดปกติที่ใส่เอง
    pick = list(np.linspace(0, len(X) - 1, 10).astype(int)) + list(np.argsort(ref)[-3:])
    tests = [X.iloc[i].to_numpy() for i in pick]
    for col, shift in (("p", -0.5), ("tds", 30.0), ("t", 1.5)):  # ใส่ความผิดปกติ 3 นาทีกลางข้อมูล
        d = df.copy()
        mid = len(d) // 2
        d.iloc[mid:mid + 3, d.columns.get_loc(col)] += shift
        tests.append(features(d.iloc[:mid + 3])[C_COLS].iloc[-1].to_numpy())
    tests = np.array(tests, np.float64).astype(np.float32)
    expect = -m.score_samples(pd.DataFrame(tests.astype(np.float64), columns=C_COLS))

    nodes = len(feat)
    lines = [
        "// GENERATED by ai/export_model.py from ai/" + MODEL_FILE + ". Do not edit by hand:",
        "// retrain (train.py), then run export_model.py again and rebuild the gateway.",
        f"// Isolation Forest {M['ver']}, {len(root)} trees, {nodes} nodes ({nodes * 7 // 1024} KB in flash),",
        f"// trained on {M['data']} ({df.index.min():%Y-%m-%d %H:%M} .. {df.index.max():%Y-%m-%d %H:%M} Thai time).",
        "// Include ONLY from ai_core.h: the arrays are static, every includer gets its own copy.",
        "#pragma once",
        "#include <stdint.h>",
        "",
        f'constexpr char    AI_MODEL_VER[]  = "{M["ver"]}";',
        f"constexpr int     AI_FEATURES     = {len(C_COLS)};  // " + ", ".join(C_COLS),
        f"constexpr int     AI_TREES        = {len(root)};",
        f"constexpr int     AI_MIN_MINUTES  = {MIN_MINUTES};  // train.py: fewer in the 10-min window = not scored",
        f"constexpr double  AI_DENOM        = {denom!r};  // trees x c(max_samples={m.max_samples_})",
        f"constexpr float   AI_THR          = {c_float(M['thr'])};  // score above this = anomaly",
        f"constexpr uint8_t AI_LEAF         = {LEAF};",
        "",
        c_array("uint32_t", "AI_ROOT", root, str),
        c_array("uint8_t", "AI_FEAT", feat, str, 24),
        c_array("uint16_t", "AI_RIGHT", right, str, 24),
        c_array("float", "AI_VAL", val, c_float),
        "",
        "// Boot self-test: feature rows and the score scikit-learn gives them.",
        f"constexpr int AI_TEST_N = {len(tests)};",
        f"static const float AI_TEST_X[AI_TEST_N][AI_FEATURES] = {{\n  "
        + ",\n  ".join("{" + ", ".join(c_float(v) for v in row) + "}" for row in tests) + "\n};",
        "static const double AI_TEST_SCORE[AI_TEST_N] = {" + ", ".join(repr(float(s)) for s in expect) + "};",
        "",
    ]
    with open(OUT, "w", newline="\n") as f:
        f.write("\n".join(lines))
    print(f"wrote {os.path.normpath(OUT)}: {len(root)} trees, {nodes} nodes (~{nodes * 7 // 1024} KB flash), "
          f"thr {M['thr']:.3f}, {len(tests)} self-test rows")
