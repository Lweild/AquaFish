"""ฝึก Isolation Forest จากข้อมูลสภาวะปกติ แล้วตรึง threshold จากชุด validation

  python train.py                  # ใช้ data/normal.csv (ได้จาก fetch_supabase.py)
  python train.py data/fake.csv    # ทดสอบท่อด้วยข้อมูลจำลอง (predict.py จะไม่ยอมใช้โมเดลนี้)
"""
import os
import sys

import joblib
import numpy as np
import pandas as pd
from sklearn.ensemble import IsolationForest

BASE = os.path.dirname(os.path.abspath(__file__))
COLS = ["t", "p", "tds", "tu"]  # อุณหภูมิ, pH, TDS (ppm), ความขุ่น (โวลต์)
LOCAL_TZ = "Asia/Bangkok"
MIN_MINUTES = 8  # ต้องมีข้อมูลอย่างน้อย 8 ใน 10 นาทีย้อนหลัง ไม่งั้นถือว่า "ข้อมูลไม่พอ"


def to_local(ts):
    """เวลาจาก Supabase (UTC) -> เวลาไทยแบบไม่มี tz; ใช้ทั้งตอนฝึกและตอนตรวจสด ให้ตรงกัน"""
    # ISO8601: แถวจาก Gateway (เวลา NTP) ไม่มีเศษวินาที แต่แถวที่ใช้ now() ของฐานข้อมูลมี
    # ถ้าปล่อยให้ pandas เดารูปแบบจากแถวแรก แถวอีกแบบจะทำให้ทั้งสคริปต์ล้ม
    return pd.to_datetime(ts, utc=True, format="ISO8601").dt.tz_convert(LOCAL_TZ).dt.tz_localize(None)


def per_minute(df):
    """แถวดิบ (index = เวลา) -> ค่าเฉลี่ยรายนาที; นาทีที่เซนเซอร์ตัวใดหายไปทั้งนาทีจะถูกตัดทิ้ง"""
    return df[COLS].resample("1min").mean().dropna()


MODEL_FILE = "model.joblib"  # predict.py โหลดไฟล์ชื่อเดียวกันนี้
BLOCK = "30min"             # ขนาดช่วงเวลาที่ใช้แบ่ง train / validation
LEVEL = ["t"]               # ใช้ค่าจริง: อุณหภูมิ
CHANGE = ["t", "p", "tds"]  # ดูการเปลี่ยนแปลงใน 10 นาที (ไม่ดูระดับ)


def features(df):
    """อุณหภูมิ: ค่าจริง + ค่าเฉลี่ย 10 นาที (_m)
    อุณหภูมิ/pH/TDS: ส่วนเบี่ยงเบนย้อนหลัง 10 นาที (_s) + ระยะห่างจากค่าเฉลี่ย 10 นาที (_d)
    pH ไม่ใช้ค่าจริง: ช่วง pH ที่ยอมรับได้ให้การเช็กโปรไฟล์ปลาตัดสิน (ข้อมูลฝึกมีแค่ 6.84-7.32
    ถ้าใช้ค่าจริง pH 6.95 ก็ถูกมองว่าแปลกแล้ว) AI ยังจับ pH ที่กระโดดเร็วได้จาก _s/_d
    TDS ไม่ใช้ค่าจริง เพราะเปลี่ยนน้ำแล้วระดับย้ายไปที่ใหม่ (ตามสเปก "trend-only")
    ความขุ่นไม่อยู่ใน AI เลย: แค่เปลี่ยนที่ตั้งหรือแหล่งจ่ายไฟของ Gateway ค่าก็แกว่งเกินข้อมูลฝึก
    (6 ธ.ค. แกว่ง 0.010 V เทียบกับไม่เกิน 0.0035 V) ทั้งที่น้ำปกติ จึงใช้กฎ "ต่ำกว่า 2.0 V = ขุ่นมาก"
    ในการเช็กก่อนให้อาหารแทน (src/gateway/meal.cpp)
    แถวที่มีข้อมูลย้อนหลังน้อยกว่า MIN_MINUTES นาที (เช่น หลังบอร์ดรีบูต) จะถูกตัดทิ้ง
    ทั้งตอนฝึกและตอนตรวจสด จึงไม่มีการให้คะแนนจากข้อมูลแค่ 1-2 นาที"""
    r = df[CHANGE].rolling("10min", min_periods=MIN_MINUTES)
    mean = r.mean()
    return pd.concat(
        [df[LEVEL], mean[LEVEL].add_suffix("_m"), r.std().add_suffix("_s"),
         (df[CHANGE] - mean).add_suffix("_d")], axis=1
    ).dropna()


def split_blocks(X):
    """แบ่งเป็นก้อนละ 30 นาที: ก้อนที่ 3, 6, 9 ของทุก 10 ก้อน (30%) เป็น validation ที่เหลือฝึก
    ไม่ใช้ "70% แรก / 30% ท้าย" เพราะข้อมูลมีรอบกลางวัน-กลางคืน: ถ้าฝึกกลางคืนแล้ววัดเกณฑ์จากช่วงเช้า
    ช่วงเช้าจะดูแปลกทั้งหมด เกณฑ์จึงสูงเกินจนจับความผิดปกติแทบไม่ได้ (ทดสอบแล้ว: จับ pH ตก 5/24 ครั้ง
    เทียบกับ 16/24 เมื่อแบ่งแบบก้อน) ยังแบ่งตามเวลา ไม่สุ่มทีละนาที เพราะนาทีติดกันแทบเหมือนกัน"""
    block = ((X.index - X.index[0]) // pd.Timedelta(BLOCK)).astype(int)
    val = (block % 10).isin([2, 5, 8])
    return X[~val], X[val]


if __name__ == "__main__":
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(BASE, "data", "normal.csv")
    df = pd.read_csv(path, parse_dates=["ts"]).set_index("ts")
    X = features(df)
    if len(X) < 200:
        raise SystemExit(f"ข้อมูลน้อยเกินไป ({len(X)} แถวหลังทำ feature) ต้องเก็บภาวะปกติให้นานกว่านี้")

    train, val = split_blocks(X)

    model = IsolationForest(n_estimators=200, random_state=0).fit(train)
    val_score = -model.score_samples(val)           # ยิ่งสูง = ยิ่งผิดปกติ
    thr = float(np.percentile(val_score, 99))       # 1% ของภาวะปกติใน validation เกินเกณฑ์
    all_flagged = float((-model.score_samples(X) > thr).mean() * 100)

    joblib.dump(
        # data = ชื่อไฟล์ที่ใช้ฝึก: predict.py ใช้เช็กว่าไม่ใช่โมเดลจากข้อมูลจำลอง
        {"model": model, "thr": thr, "cols": list(X.columns), "ver": "v4",
         "data": os.path.basename(path)},
        os.path.join(BASE, MODEL_FILE),
    )
    print(f"threshold = {thr:.3f} | train {len(train)} rows | val {len(val)} rows | "
          f"data {os.path.basename(path)}")
    # อัตราแจ้งเตือนผิดบนข้อมูลปกติทั้งหมด (โดยประมาณ = โอกาสที่มื้อหนึ่งถูกพักโดยไม่จำเป็น)
    print(f"flagged on the normal data itself: {all_flagged:.1f}% of minutes | "
          f"temp {X.t.min():.1f}-{X.t.max():.1f} C seen")
