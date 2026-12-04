"""สร้างข้อมูลจำลอง (ใช้เทสต์ท่อเท่านั้น ห้ามอ้างเป็นผลทดลองจริงของโปรเจกต์)

เขียนลง data/fake.csv (ไม่ใช่ normal.csv) เพื่อไม่ให้ปนกับข้อมูลจริง:
  python make_fake.py
  python train.py data/fake.csv
"""
import os
import numpy as np
import pandas as pd

BASE = os.path.dirname(os.path.abspath(__file__))
os.makedirs(os.path.join(BASE, "data"), exist_ok=True)

n = 60 * 48  # 48 ชั่วโมง สรุปรายนาที
ts = pd.date_range("2026-11-20", periods=n, freq="min")
rng = np.random.default_rng(0)

df = pd.DataFrame({
    "ts": ts,
    "t": 27 + 0.5 * np.sin(np.arange(n) / 230) + rng.normal(0, 0.05, n),
    "p": 7.0 + rng.normal(0, 0.03, n),
    "tds": 160 + rng.normal(0, 1.5, n),
    "tu": 1.0 + rng.normal(0, 0.02, n),  # turbidity_v เป็นโวลต์ (ของจริงอยู่ราว 0.3-1.9 V)
})
df.to_csv(os.path.join(BASE, "data", "fake.csv"), index=False)
print("saved", len(df), "rows -> data/fake.csv")
