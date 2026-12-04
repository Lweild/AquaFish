# AI: anomaly detection (Isolation Forest)

Runs on the laptop. Learns what *normal* water data looks like for one node, then scores
every completed minute and writes `normal` / `anomaly` / `unavailable` to `ai_results`.
The gateway feeds only when the newest row for that node is `normal` and under 120 s old.

```powershell
cd ai
python -m venv .venv
.\.venv\Scripts\pip install -r requirements.txt
$env:SUPABASE_URL="https://xxxx.supabase.co"
```

1. **Pipe test (fake data only):** `python make_fake.py` then `python train.py data/fake.csv`.
   `predict.py` refuses a model trained on fake data.
2. **Collect normal data:** calibrate pH first, keep every probe in water, run node + gateway
   for ~24 h (day and night). Then, with the publishable key:
   `python fetch_supabase.py --node node1 --start "...+07:00" --end "...+07:00"` and check the
   printed min/max look sane.
3. **Train:** `python train.py` → `model_v1.joblib`.
4. **Run live:** create the table once with `ai_results.sql`, set `$env:SUPABASE_KEY` to the
   secret key (laptop only, never in Git or the dashboard), then `python predict.py`.

Files: `train.py` holds the shared `per_minute()` / `features()` used by both training and
live scoring, so the two can never drift apart.
