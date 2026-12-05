"""ตรวจจับสด: อ่านตาราง readings (Supabase) -> ให้คะแนน Isolation Forest แยกทีละ node -> เขียนผลลงตาราง ai_results

ตั้งตัวแปร (PowerShell) ห้าม commit:
  $env:SUPABASE_URL="https://xxxx.supabase.co"
  $env:SUPABASE_KEY="sb_secret_..."   # ใช้บน Laptop นี้เท่านั้น ห้ามใส่ใน Dashboard/Git
ต้องสร้างตาราง ai_results ก่อน (ai_results.sql)

กติกาที่ Gateway ต้องใช้ก่อนให้อาหาร (ของ node นั้น):
  แถวล่าสุดใน ai_results ต้องมี status = 'normal' และ created_at ไม่เก่ากว่า 120 วินาที
  ไม่มีแถว / แถวเก่า / 'anomaly' / 'unavailable' -> พักมื้อ
  สคริปต์นี้เขียนแถวใหม่ทุกครั้งที่ครบนาที ถ้ามันล่ม แถวจะเก่าลงเอง -> Gateway พักมื้อ
"""
import os
import time
from email.utils import parsedate_to_datetime

import joblib
import pandas as pd
import requests

from train import BASE, COLS, LOCAL_TZ, MODEL_FILE, features, per_minute, to_local  # ชุดเดียวกับตอนฝึก

URL = os.environ["SUPABASE_URL"].rstrip("/")
KEY = os.environ["SUPABASE_KEY"]
H = {"apikey": KEY, "Authorization": f"Bearer {KEY}"}
M = joblib.load(os.path.join(BASE, MODEL_FILE))
if "fake" in M.get("data", "fake"):
    raise SystemExit(f"{MODEL_FILE} ไม่ได้ฝึกจากข้อมูลจริง: รัน fetch_supabase.py แล้ว train.py ใหม่ก่อน")
RAW = {"temp_c": "t", "ph": "p", "tds_ppm": "tds", "turbidity_v": "tu"}
FRESH_S = 60  # ข้อมูลเก่ากว่านี้ = AI ไม่พร้อม (เท่ากับที่ Dashboard ใช้)


def window():
    """แถวดิบ 13 นาทีล่าสุดของทุก node + เวลาปัจจุบันตามนาฬิกาของ Supabase"""
    since = (pd.Timestamp.now(tz="UTC") - pd.Timedelta("13min")).isoformat()
    r = requests.get(f"{URL}/rest/v1/readings", headers=H, timeout=10, params=[
        ("select", "measured_at,node_id," + ",".join(RAW)), ("measured_at", f"gte.{since}"),
        ("order", "measured_at.asc"), ("limit", 3000)])
    r.raise_for_status()
    # ใช้นาฬิกาของ server (header Date) เหมือน Dashboard: ถ้านาฬิกา Laptop เพี้ยน อายุข้อมูลจะผิด
    try:
        now = pd.Timestamp(parsedate_to_datetime(r.headers["Date"]))
    except (KeyError, TypeError, ValueError):
        now = pd.Timestamp.now(tz="UTC")
    df = pd.DataFrame(r.json(), columns=["measured_at", "node_id", *RAW]).rename(columns=RAW)
    df["ts"] = to_local(df["measured_at"])
    df[COLS] = df[COLS].astype(float)
    return df, now.tz_convert(LOCAL_TZ).tz_localize(None)


def decide(age_s, score, thr):
    """ผลของ node หนึ่ง: 'normal' / 'anomaly' / 'unavailable'
    age_s: กี่วินาทีแล้วตั้งแต่แถวล่าสุดที่เซนเซอร์ครบ
    score: คะแนนความผิดปกติของนาทีล่าสุดที่ครบ หรือ None ถ้าข้อมูลย้อนหลังไม่ถึง MIN_MINUTES นาที
    thr:   เกณฑ์จาก train.py (score > thr = ผิดปกติ)"""
    # เช็กความพร้อมก่อน: คะแนนจากข้อมูลเก่าบอกสภาพน้ำ "ตอนนั้น" ไม่ใช่ตอนนี้
    # จึงรายงานเป็น unavailable (ข้อมูลไม่พร้อม) ไม่ใช่ anomaly (น้ำผิดปกติ)
    if age_s > FRESH_S or score is None or score != score:  # score != score คือ NaN
        return "unavailable"
    return "anomaly" if score > thr else "normal"


def evaluate(raw, now):
    """ผลของแต่ละ node ใน raw โดยให้คะแนนเฉพาะนาทีที่ครบแล้ว"""
    out = []
    for node, g in raw.groupby("node_id"):  # แยกทีละ node: ค่าเฉลี่ยข้ามตู้ไม่มีความหมาย
        g = g.set_index("ts")
        done = per_minute(g)
        # ตัดนาทีปัจจุบันทิ้ง: ยังมีแค่ 1-2 ค่า ทำให้ feature _s ต่างจากตอนฝึกจนแจ้งเตือนผิด
        done = done[done.index < now.floor("1min")]
        if done.empty:
            continue  # ไม่เขียนอะไร -> แถวเก่าลง -> Gateway ถือว่า AI ไม่พร้อม
        minute = done.index[-1]
        X = features(done)
        score = None
        if not X.empty and X.index[-1] == minute:
            score = float(-M["model"].score_samples(X.iloc[[-1]][M["cols"]])[0])
        # นับอายุจากแถวที่เซนเซอร์ครบ: ถ้าโพรบหลุด แถวยังมาแต่ค่าหาย ต้องถือว่าข้อมูลเก่า
        age = (now - g.dropna(subset=COLS).index.max()).total_seconds()
        out.append({"node_id": node, "minute": minute.tz_localize(LOCAL_TZ).isoformat(),
                    "status": decide(age, score, M["thr"]),
                    "score": None if score is None else round(score, 3),
                    "thr": round(M["thr"], 3), "data_age_s": round(age, 1), "model": M["ver"]})
    return out


def post(row):
    requests.post(f"{URL}/rest/v1/ai_results", timeout=10, json=row,
                  headers={**H, "Content-Type": "application/json", "Prefer": "return=minimal"}
                  ).raise_for_status()


if __name__ == "__main__":
    last = {}  # node_id -> (minute, status) ที่เขียนล่าสุด: เขียนใหม่เมื่อครบนาทีใหม่หรือ status เปลี่ยน
    while True:
        try:
            raw, now = window()
            for row in evaluate(raw, now):
                key = (row["minute"], row["status"])
                if last.get(row["node_id"]) != key:
                    post(row)
                    last[row["node_id"]] = key
                    print(row)
        except Exception as e:
            print("error:", e)  # ถ้าล่ม แถวใน ai_results จะเก่าลง -> Gateway พักมื้อ
        time.sleep(10)
