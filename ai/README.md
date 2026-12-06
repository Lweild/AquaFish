# AI: anomaly detection (Isolation Forest)

Trained on the laptop, **runs on the ESP32 gateway** (E7). The model learns what *normal*
water data looks like for one node; the gateway scores every completed minute itself and
feeds only when the newest verdict is `normal` and under 120 s old. Each verdict is also
written to `ai_results` (model `v4-esp32`) for the dashboard.

The laptop scorer (`predict.py`) is kept as a **backup**: on the gateway console, `ai laptop`
makes the meal check use the laptop's `ai_results` rows instead, `ai edge` switches back, and
`ai` shows which one is active plus the on-board self-test.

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
3. **Train:** `python train.py` → `model.joblib` (v4). Features per minute: 10-min std and
   distance from the 10-min mean for temperature, pH and TDS, plus the value and 10-min mean of
   temperature. The model does **not** judge the pH level (the fish profile does) and does not
   see turbidity at all: its reading wanders with the gateway's 5 V supply (moving the gateway to
   a charger on 6 Dec gave nonstop false anomalies), so the meal check uses a plain rule instead,
   turbidity below 2.0 V = very cloudy. The AI still catches sudden changes: on the training data
   a 1-minute pH spike +0.6 was caught 20/24, a pH step -0.5 24/24, a TDS step +30 ppm 24/24; a
   slow temperature step is weak (5/24) but the fish profile covers the temperature range.
   The threshold is the 99th percentile on 30-min blocks spread over the whole run (not the last
   30%, which after a night of data is all morning and sets the threshold too high). It prints
   how many normal minutes it would flag: roughly the share of meals skipped on normal water.
4. **Put it on the gateway:** `python export_model.py` writes `../src/gateway/ai_model.h`, then
   rebuild and flash the gateway (`pio run -e gateway -t upload`). The script refuses to write
   if the model came from fake data, if `train.py`'s features changed (then `features()` in
   `src/gateway/ai_core.h` must change too), or if the board-style float32 scoring differs from
   scikit-learn on any normal minute. At boot the gateway prints a self-test line: 16 stored rows
   scored on the board vs scikit-learn's own answers, and how many µs one score takes.
5. **Backup (optional):** create the table once with `ai_results.sql`, set `$env:SUPABASE_KEY`
   to the secret key (laptop only, never in Git or the dashboard), then `python predict.py`.
   Its rows and the gateway's rows sit side by side in `ai_results` (compare `model`).

Files: `train.py` holds the shared `per_minute()` / `features()` used by training and by
`predict.py`; `src/gateway/ai_core.h` is the same math in C++. It was checked against Python by
replaying all of `data/raw.csv` (963 scored minutes: 0 different normal/anomaly decisions).
