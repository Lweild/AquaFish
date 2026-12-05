"""ดึงตาราง readings จาก Supabase (ของ node เดียว) -> สรุปรายนาที -> data/normal.csv

ตั้งตัวแปรก่อนรัน (PowerShell) ห้าม commit ค่าเหล่านี้:
  $env:SUPABASE_URL="https://xxxx.supabase.co"
  $env:SUPABASE_KEY="sb_publishable_..."   # พอแล้ว: ตาราง readings เปิด SELECT ให้ anon

รัน (ระบุช่วงที่เป็นภาวะปกติเท่านั้น: ปรับเทียบ pH แล้ว, โพรบอยู่ในน้ำตลอด):
  python fetch_supabase.py --node node1 --start "2026-11-28T12:00:00+07:00" --end "2026-11-29T12:00:00+07:00"
"""
import argparse
import os

import pandas as pd
import requests

from train import BASE, COLS, per_minute, to_local  # สรุปรายนาทีแบบเดียวกับ predict.py

URL = os.environ["SUPABASE_URL"].rstrip("/")
KEY = os.environ["SUPABASE_KEY"]
TABLE = os.environ.get("SUPABASE_TABLE", "readings")
HEAD = {"apikey": KEY, "Authorization": f"Bearer {KEY}"}

# ชื่อคอลัมน์ในตาราง readings -> ชื่อที่โค้ด AI ใช้
COLMAP = {"measured_at": "ts", "temp_c": "t", "ph": "p", "tds_ppm": "tds", "turbidity_v": "tu"}
KEYS = ["node_id", "boot_id", "seq"]  # ใช้ตัดแพ็กเก็ตซ้ำ (Node ส่งซ้ำเมื่อ ACK หาย)


def fetch(node, start, end):
    rows, offset, page = [], 0, 1000  # Supabase จำกัดแถวต่อคำขอ จึงต้องแบ่งหน้า
    while True:
        # เรียงด้วย id ด้วย: ถ้าเวลาซ้ำกัน การแบ่งหน้าด้วย offset จะไม่ข้ามหรือซ้ำแถว
        params = [("select", ",".join(list(COLMAP) + KEYS)), ("node_id", f"eq.{node}"),
                  ("order", "measured_at.asc,id.asc"), ("limit", page), ("offset", offset)]
        if start:
            params.append(("measured_at", f"gte.{start}"))
        if end:
            params.append(("measured_at", f"lt.{end}"))
        r = requests.get(f"{URL}/rest/v1/{TABLE}", headers=HEAD, params=params, timeout=30)
        r.raise_for_status()
        chunk = r.json()
        rows += chunk
        if len(chunk) < page:
            return rows
        offset += page


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--node", default="node1", help="ฝึกจากทีละ node (ค่าเฉลี่ยข้าม node ไม่มีความหมาย)")
    ap.add_argument("--start")
    ap.add_argument("--end", help="ไม่รวมเวลานี้")
    ap.add_argument("--exclude", action="append", default=[], metavar="START/END",
                    help='ช่วงที่ไม่ใช่ภาวะปกติ (เช่น มีคนจับโพรบ) เวลาไทย ใส่ได้หลายครั้ง: '
                         '--exclude "2026-12-04 21:49/2026-12-04 21:52" (ไม่รวม END)')
    a = ap.parse_args()

    rows = fetch(a.node, a.start, a.end)
    if not rows:
        raise SystemExit("ไม่พบข้อมูล (เช็กช่วงเวลา, node_id และสิทธิ์ RLS ของตาราง readings)")

    raw = pd.DataFrame(rows)
    n0 = len(raw)
    raw = raw.drop_duplicates(subset=KEYS)
    df = raw.rename(columns=COLMAP)
    df["ts"] = to_local(df["ts"])
    for c in COLS:
        df[c] = pd.to_numeric(df[c], errors="coerce")

    os.makedirs(os.path.join(BASE, "data"), exist_ok=True)
    df.to_csv(os.path.join(BASE, "data", "raw.csv"), index=False)
    per_min = per_minute(df.set_index("ts"))
    for span in a.exclude:  # ตัดเป็นรายนาที; features() ใช้หน้าต่างตามเวลา จึงไม่เอาค่าข้ามช่องที่ตัดไปปน
        start, end = (pd.Timestamp(s.strip()) for s in span.split("/"))
        drop = (per_min.index >= start) & (per_min.index < end)
        per_min = per_min[~drop]
        print(f"excluded {span}: {int(drop.sum())} min")
    if per_min.empty:
        missing = [c for c in COLS if df[c].isna().all()]
        raise SystemExit(f"ไม่มีนาทีไหนที่เซนเซอร์ครบ (คอลัมน์ที่ว่างทั้งหมด: {missing or 'ไม่มี'})")
    per_min.reset_index().to_csv(os.path.join(BASE, "data", "normal.csv"), index=False)
    print(f"raw {n0} -> {len(df)} rows (หลังตัดซ้ำ) -> 1-min {len(per_min)} rows | "
          f"{per_min.index.min()} .. {per_min.index.max()}")
    print(per_min.describe().round(2).to_string())  # ดูด้วยตาก่อนฝึก: ค่าต้องสมเหตุสมผล
