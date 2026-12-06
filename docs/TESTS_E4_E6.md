# Testing E4 (reliable communication) and E6 (OTA)

Run each test once before the demo, and paste the log lines and SQL results into the report
(section IV, Test Plan). Open the gateway console with
`pio device monitor -b 115200 --port COMy` and, in a second terminal, the node's with `--port COMx`.

---

## E4 part A: ACK / retry / duplicate drop (node ↔ gateway)

| # | Do this | Expected node log | Expected gateway log |
|---|---|---|---|
| A1 | Normal run, both boards on | `seq=N -> ACKed (try 1, ch X)` | `rx node1 boot=… seq=N (… dBm) -> HTTP 201` |
| A2 | Press the gateway's EN (reset) button | `seq=N -> no ACK (try 1/3)` … `(try 3/3)`, then `ACKed` again once the gateway is back | boot lines, then rows again |
| A3 | Duplicate drop (see below) | several `no ACK` tries for one seq | `… -> duplicate, dropped, ACKed again` |

**A3, forcing duplicates:** in `src/node/main.cpp`, set `ACK_WAIT_MS = 1` temporarily and flash the
node. It now re-sends before the ACK can come back, so the gateway receives the same `seq` 2–3
times. It must drop the repeats but ACK them again. Check that the table still has one row per seq:

```sql
select node_id, boot_id, seq, count(*) from readings
group by 1,2,3 having count(*) > 1;          -- must return no rows
```

Set `ACK_WAIT_MS` back to `250` and re-flash the node afterwards.

**Metric (packet delivery rate):** rows received ÷ packets sent, per node boot:

```sql
select node_id, boot_id, count(*) as received, max(seq) + 1 as sent,
       round(100.0 * count(*) / (max(seq) + 1), 1) as delivery_pct
from readings group by 1,2 order by max(measured_at) desc limit 5;
```

---

## E4 part B: store-and-forward during a cloud outage

**Cut the internet, not the WiFi.** Turn off the phone's **mobile data** and leave the hotspot on.
If the hotspot itself is off, the gateway's WiFi reconnect scans every channel and the node loses
the ESP-NOW link too. That tests something else.

| # | Do this | Expected gateway log |
|---|---|---|
| B1 | Turn off mobile data for ~2 min | `rx node1 … -> <error>, kept in outbox (N waiting)`. Console `tasks` shows `outbox: N rows waiting in flash`. The node keeps getting ACKs. |
| B2 | Turn mobile data back on | within ~15 s: `rx node1 … [outbox] -> HTTP 201` lines, then `outbox: empty, all buffered rows sent` |
| B3 | (robustness) During B1, unplug the gateway, plug it back in, then restore mobile data | at boot: `outbox: N rows waiting from before this boot`, then the same as B2 |

Then check that the buffered rows arrived late but with their real measurement time, and that
the outage left no seq gap:

```sql
select seq, measured_at, received_at, received_at - measured_at as delay
from readings where received_at - measured_at > interval '30 seconds'
order by measured_at desc limit 30;
```

On the dashboard, the graph must have no gap over the outage (it plots `measured_at`).

The outbox holds 96 KB, about 3 hours at one node every 5 s. Beyond that the newest rows are dropped
and logged as `outbox full … LOST`.

---

## E6: OTA update of the gateway

One-time setup:
1. `include/secrets.h` has `OTA_PASSWORD` (any long random string).
2. Flash once over USB: `pio run -e gateway -t upload --upload-port COMy`.
3. The boot log shows `ota: ready at aquafish-gw.local / <IP>`. The laptop must be on the **same hotspot**.

The test:

| # | Do this | Expected |
|---|---|---|
| C1 | Change `FW_VERSION` in `src/gateway/gateway.h` (e.g. `"gw-2026-12-07b"`) | — |
| C2 | `pio run -e gateway_ota -t upload` (or add `--upload-port <IP>`) | gateway: `ota: update started -> maintenance mode ON, feeding halted`, `ota: 10%` … `100%`, reboot |
| C3 | During the upload, type `meal` in the gateway console | `meal skipped: maintenance mode` (proves feeding is halted) |
| C4 | After the reboot | `[gateway] firmware gw-2026-12-07b, image md5 …` (new version), and a Discord alert "Firmware updated over the air" |

If it fails:
- `No response from device`: Windows Firewall is blocking Python (allow it), the hotspot has client
  isolation (try another phone), or mDNS doesn't resolve (use `--upload-port <IP>`).
- `Authentication Failed`: the `OTA_PASSWORD` in `secrets.h` differs from the one the gateway was
  built with. Flash once over USB again.
- A failed or cut-off upload is harmless: the update goes into the other app slot, so the old
  firmware keeps running.
