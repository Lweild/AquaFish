# Measured metrics (report section IV, Quantitative Metrics)

All numbers come from the real system's rows in Supabase (`public.readings`, `public.ai_results`,
`public.alerts`, `net._http_response`), measured on 6 Dec 2026 at about 18:00 (Thailand time).
The SQL used is under each metric, so anyone can re-run it. One physical node (`node1`) sends one
packet every 5 s (measured: 5.00–5.03 s per `seq` in every boot).

| Metric | Result |
|---|---|
| Packet delivery, node → gateway → cloud, normal operation | **99.993 %** (29,500 of 29,502 packets; 2 lost) |
| Packet delivery, whole log including gateway restarts / re-flashing | 98.73 % (29,500 of 29,878) |
| Uptime over the continuous run (4 Dec 21:28 → 6 Dec 09:40, 36.2 h) | **99.54 %** of minutes have data (2,162 of 2,172) |
| Gateway → cloud latency (gateway receive → row stored) | median **≤ 0.63 s**, p95 ≤ 1.08 s, p99 ≤ 1.15 s, max 5.7 s (29,480 rows) |
| Event → Discord notification (alert raised → Discord answered) | median **1.35 s**, p95 5.97 s, max 6.94 s (22 alerts) |
| Discord delivery | 34 of 34 alerts with a stored response: HTTP 204 |
| On-board AI (E7), board vs scikit-learn | 16/16 self-test rows identical at every boot (max difference 0); replay of 963 minutes: 0 different decisions |
| On-board AI inference time (ESP32, 240 MHz) | 7.3–11.7 ms per minute scored (features + 200 trees) |
| On-board AI, synthetic faults injected into normal data | pH step −0.5: 24/24, TDS step +30 ppm: 24/24, 1-min pH spike +0.6: 20/24, slow temperature step: 5/24 |
| On-board AI v4, live on 6 Dec | 156 minutes scored: 144 normal, 12 anomaly; all 12 fall in the 2 windows where the tank was visibly disturbed (see 4) |

## 1. Packet delivery rate

Every packet carries `(node_id, boot_id, seq)`. `seq` restarts at 0 when the node boots, and
the database keeps one row per packet (unique index). So, per node boot, **sent = max(seq) −
min(seq) + 1** and **delivered = distinct seq stored**. A packet counts as lost only if all 3
ESP-NOW tries failed (E4 ACK/retry) or the gateway was not running.

```sql
select boot_id, count(distinct seq) delivered, max(seq)-min(seq)+1 sent
from public.readings where node_id='node1' group by boot_id;
```

| Boots | Delivered / sent | Notes |
|---|---|---|
| 9 boots, 4 Dec 21:18 → 6 Dec 10:06 (incl. the 36 h run) | 26,167 / 26,167 (100 %) | |
| boot 1280156534, 6 Dec 10:09–12:00 | 1,044 / 1,330 | gateway re-flashed / restarted 4 times |
| boot 1955817401, 6 Dec 12:30–13:52 | 911 / 992 | gateway restarted 4 times |
| boot 1538317924, 6 Dec 15:46–17:42 | 1,378 / 1,389 | gateway restarted twice (incl. one OTA update) |

Of the 378 lost packets, 376 fall in gaps that end exactly when the gateway came back from a
restart (its first row has no NTP time yet; `gateway_restart` alerts at the same seconds). The
gateway was off, so there was nobody to receive. Only **2 packets** (seq 829 and 895 of boot
1280156534, 6 Dec 11:18 and 11:24) were lost while both boards were running: 2 of 29,502.

To list the gaps:

```sql
with r as (select boot_id, seq, measured_at, lag(seq) over w ps, lag(measured_at) over w pt
  from public.readings where node_id='node1' window w as (partition by boot_id order by seq))
select boot_id, ps+1 gap_from, seq-1 gap_to, seq-ps-1 lost, pt last_before, measured_at first_after
from r where seq-ps > 1 order by pt;
```

## 2. Uptime (continuous run)

The run used to collect the AI's training data: node and gateway left alone from 4 Dec 21:28
to 6 Dec 09:40 (36.2 h, day and night). A minute counts as up if at least one reading from
`node1` was stored for it.

```sql
with m as (select distinct date_trunc('minute', measured_at) t from public.readings where node_id='node1')
select count(*) from m
where t >= '2026-12-04 21:28+07' and t < '2026-12-06 09:40+07';   -- 2162 of 2172 minutes
```

The only gap: 5 Dec 18:46 → 18:57 (10 min). Both boards restarted then (the node got a new
`boot_id`, and the gateway's first row after it had no NTP time yet). After the restart both
came back without help.

## 3. Latency

**Gateway → cloud.** `measured_at` is the gateway's NTP time when it took the packet from the
radio queue; `received_at` is set by the database when the row is inserted. `measured_at` is
stored in whole seconds (cut, not rounded), so each value is an **upper bound**: the real delay
is up to 1 s shorter. Rows without NTP time (20 rows straight after a gateway boot) are left out.
No row was re-sent from the outbox in this period (none more than 30 s late).

```sql
select percentile_cont(array[0.5,0.95,0.99]) within group (order by extract(epoch from received_at - measured_at))
from public.readings where node_id='node1' and measured_at = date_trunc('second', measured_at);
```

**Sensor → dashboard** adds: ESP-NOW hop (one packet + ACK, a few ms) + the dashboard's poll
every 5 s (0–5 s, 2.5 s on average). Expected total: about 3 s on average, at most about 6 s.
Not measured end to end yet. It needs a clock on the node, or a video showing the serial log and
the dashboard side by side.

**Event → Discord.** `alerts.created_at` is the gateway's time when it raised the alert;
`net._http_response.created` is when Discord answered the database trigger's request. This
covers the gateway's queue, the HTTPS insert, the trigger and Discord.

```sql
select percentile_cont(array[0.5,0.95]) within group (order by extract(epoch from r.created - a.created_at))
from public.alerts a join net._http_response r on r.id = a.discord_req
where a.created_at = date_trunc('second', a.created_at);
```

Note: pg_net deletes stored responses after about 6 hours. For the report, keep a screenshot
of the Discord channel as well.

## 4. AI

**Board = scikit-learn.** `export_model.py` refuses to write `ai_model.h` if any float32 score
differs from scikit-learn. At every boot the gateway scores 16 stored rows and compares them
with scikit-learn's answers. Log line on 6 Dec: `self-test passed (max diff 0.0e+00, 7283 us per score)`.
The C++ features (`ai_core.h`) were replayed against Python on all of `ai/data/raw.csv`:
963 scored minutes, 0 different normal/anomaly decisions.

**Detection on synthetic faults** (`train.py`, faults added to normal training data, 24 tries each):
pH step −0.5 24/24, TDS step +30 ppm 24/24, 1-minute pH spike +0.6 20/24, slow temperature step
5/24. The last one is weak, but the fish profile's temperature range check covers it.

**Live on 6 Dec (model `v4-esp32`, threshold 0.582):**

```sql
select status, count(*) from public.ai_results where model='v4-esp32' group by status;
-- normal 144, anomaly 12, unavailable 66
```

- `unavailable` = less than 8 of the last 10 minutes had data. That happens for about 8 minutes
  after every gateway restart (there were many that day while testing). The meal check
  treats this as a failed check, by design.
- The 12 `anomaly` minutes fall in 2 windows:
  - 12:54–12:58: pH jumping between 6.75 and 7.2 within single minutes, and one TDS outlier
    (standard deviation in a minute 0.25 pH and 18 ppm, normally about 0.02 pH and 0.8 ppm).
    The probes were being handled during the feeder tests.
  - 17:13–17:19: right after the water-level test (water raised and lowered three times at
    17:08–17:10). TDS stepped from 202.6 to 208.3 ppm and pH drifted down to 5.93.
- Outside these 2 windows: 0 anomalies in 144 scored minutes.

These windows were not labelled in advance, so this is evidence, not a formal precision/recall.
For a proper number: write down the start and end time of each deliberate disturbance
(touching a probe, adding water, a pH buffer drop) during a test session, then count verdicts
inside and outside those times.

**Why v4.** The earlier on-board model `v3-esp32` (6 Dec 10:03–11:19) called 38 of 39 scored
minutes anomalies: it used turbidity, whose reading shifted when the gateway was moved to a
different 5 V supply. v4 leaves turbidity out of the model (the meal check uses a plain
"≥ 2.0 V" rule instead) and leaves the pH level to the fish profile.

## Not measured yet

- **Sensor accuracy against a reference instrument** (pH against a pH pen or buffer solution,
  temperature against a thermometer, TDS against a TDS pen). Simple to do: 5 readings each and
  the mean difference.
- **Outbox (E4 store-and-forward)** under a real cloud outage: no row has been re-sent from the
  outbox yet. "E4 part B" in `docs/TESTS_E4_E6.md` (turn the hotspot's internet off for a few minutes)
  produces the number of rows buffered and re-sent.
- **Power / battery life**: not part of this project (no E3); skip.
