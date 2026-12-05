# AI: anomaly detection (Isolation Forest)

Runs on the laptop. Learns what *normal* water data looks like for one node, then scores
every completed minute and writes `normal` / `anomaly` / `unavailable` to `ai_results`.
The gateway feeds only when the newest row for that node is `normal` and under 120 s old.

```powershell
cd ai
python -m venv .venv
.\.venv\Scripts\pip install -r requirements.txt
$env:SUPABASE_URL="https://xxxx.supabase.co"
$env:PYTHONIOENCODING="utf-8"   # the scripts print Thai; the default Windows console can't
```

1. **Pipe test (fake data only):** `python make_fake.py` then `python train.py data/fake.csv`.
   `predict.py` refuses a model trained on fake data.
2. **Collect normal data:** calibrate pH first, keep every probe in water, run node + gateway
   for ~24 h (day and night). Then, with the publishable key:
   `python fetch_supabase.py --node node1 --start "...+07:00" --end "...+07:00"` and check the
   printed min/max look sane.
   Leave out minutes that were not normal (someone touched a probe) with
   `--exclude "2026-12-04 21:49/2026-12-04 21:52"` (Thai time, END not included, repeatable).
3. **Train:** `python train.py` → `model.joblib`. Features per minute, for every sensor: 10-min
   std and distance from the 10-min mean. Temperature and pH also use their value and 10-min mean;
   TDS and turbidity don't, because their level moves with every water change (trend-only), so a
   new batch of water looks normal again ~15 min after the change instead of until a retrain.
   Still collect a few hours on each batch of water: pH and temperature levels are learned. The threshold is the 99th percentile on 30-min blocks spread
   over the whole run (not the last 30%, which after a night of data is all morning and sets the
   threshold too high). It prints how many normal minutes it would flag: that is roughly the
   share of meals skipped on normal water.
4. **Run live:** create the table once with `ai_results.sql`, set `$env:SUPABASE_KEY` to the
   secret key (laptop only, never in Git or the dashboard), then `python predict.py`.

Files: `train.py` holds the shared `per_minute()` / `features()` used by both training and
live scoring, so the two can never drift apart.
