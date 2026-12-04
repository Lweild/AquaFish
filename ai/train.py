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
    return pd.to_datetime(ts, utc=True).dt.tz_convert(LOCAL_TZ).dt.tz_localize(None)


def per_minute(df):
    """แถวดิบ (index = เวลา) -> ค่าเฉลี่ยรายนาที; นาทีที่เซนเซอร์ตัวใดหายไปทั้งนาทีจะถูกตัดทิ้ง"""
    return df[COLS].resample("1min").mean().dropna()


def features(df):
    """ค่าปัจจุบัน + ค่าเฉลี่ย/ส่วนเบี่ยงเบนย้อนหลัง 10 นาที
    แถวที่มีข้อมูลย้อนหลังน้อยกว่า MIN_MINUTES นาที (เช่น หลังบอร์ดรีบูต) จะถูกตัดทิ้ง
    ทั้งตอนฝึกและตอนตรวจสด จึงไม่มีการให้คะแนนจากข้อมูลแค่ 1-2 นาที"""
    r = df[COLS].rolling("10min", min_periods=MIN_MINUTES)
    return pd.concat(
        [df[COLS], r.mean().add_suffix("_m"), r.std().add_suffix("_s")], axis=1
    ).dropna()


if __name__ == "__main__":
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(BASE, "data", "normal.csv")
    df = pd.read_csv(path, parse_dates=["ts"]).set_index("ts")
    X = features(df)
    if len(X) < 200:
        raise SystemExit(f"ข้อมูลน้อยเกินไป ({len(X)} แถวหลังทำ feature) ต้องเก็บภาวะปกติให้นานกว่านี้")

    n = int(len(X) * 0.7)          # แยกตามเวลา ไม่สุ่ม
    train, val = X.iloc[:n], X.iloc[n:]

    model = IsolationForest(n_estimators=200, random_state=0).fit(train)
    val_score = -model.score_samples(val)           # ยิ่งสูง = ยิ่งผิดปกติ
    thr = float(np.percentile(val_score, 99))       # 1% ของภาวะปกติใน validation เกินเกณฑ์

    joblib.dump(
        # data = ชื่อไฟล์ที่ใช้ฝึก: predict.py ใช้เช็กว่าไม่ใช่โมเดลจากข้อมูลจำลอง
        {"model": model, "thr": thr, "cols": list(X.columns), "ver": "v1",
         "data": os.path.basename(path)},
        os.path.join(BASE, "model_v1.joblib"),
    )
    print(f"threshold = {thr:.3f} | train {len(train)} rows | val {len(val)} rows | "
          f"data {os.path.basename(path)}")
