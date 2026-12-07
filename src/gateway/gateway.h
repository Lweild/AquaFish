// AquaFish GATEWAY: what the FreeRTOS tasks share (E1).
//
//   ESP-NOW callback --rxQueue--> ingest --uploadQueue--> network --HTTPS--> Supabase
//                                   ^  |  on-board AI (E7)    ^
//                                   |  +--aiQueue-------------+  (verdicts -> ai_results)
//                                   |  +--edgeAiBox--> control (meal check)
//   sensing --gwBox (mailbox)-------+          control <--events-- console / stop ISR (E2) / OTA (E6)
//
// Each task owns its hardware, so nothing needs a lock: only network touches WiFi and
// the HTTPS client, only sensing reads the gateway's ADC sensors, only control will
// move the servo. Everything else goes through a queue or the event group.
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/event_groups.h>
#include "message.h"

// ---------------------------------------------------------------- Task table
// All four tasks run on core 1. Core 0 belongs to the WiFi / ESP-NOW driver (priority 23),
// so a slow TLS handshake here can never starve the radio. On core 1, FreeRTOS always
// runs the highest-priority task that is ready (not waiting on a queue, event or delay).
// Arduino's loop() (the serial console in main.cpp) also runs on core 1, at priority 1.
constexpr BaseType_t APP_CORE = 1;

// Priorities (higher runs first). E1 is graded on the reasons, so be ready to explain them.
// Worst case to design for: network is busy in a TLS handshake when STOP is pressed.
// Default values, not yet reviewed by the team.
constexpr UBaseType_t PRIO_CONTROL = 4;  // safety: STOP must preempt everything, even a TLS handshake
constexpr UBaseType_t PRIO_INGEST  = 3;  // a full rxQueue LOSES packets; a slow upload only delays them
constexpr UBaseType_t PRIO_SENSING = 2;  // ~5 ms of work per second, so it never starves anyone below it
constexpr UBaseType_t PRIO_NETWORK = 1;  // may block for seconds; shares slices with the console (loop)

// Stack sizes in bytes (ESP-IDF counts bytes, not words). The console's "tasks" command
// prints how much each one never used: shrink or grow these from real numbers.
constexpr uint32_t STACK_CONTROL = 6144;  // meal checks: NVS + float printf + alert text
constexpr uint32_t STACK_INGEST  = 6144;  // + on-board AI: feature math and its float printf
constexpr uint32_t STACK_SENSING = 4096;  // raiseAlert() builds a ~300 B Alert on the stack
constexpr uint32_t STACK_NETWORK = 9216;  // TLS handshake + JSON + Strings + AI warm-start replay

void controlTask(void*);  // control.cpp: feeding decisions, servo, stop / maintenance
void ingestTask(void*);   // ingest.cpp:  node packets -> duplicate filter -> upload queue + on-board AI
void sensingTask(void*);  // sensing.cpp: the gateway's own sensors, once a second
void networkTask(void*);  // network.cpp: WiFi, Supabase login, one HTTPS insert per row

extern TaskHandle_t hControl, hIngest, hSensing, hNetwork;

// ---------------------------------------------------------------- Messages between tasks
// One received ESP-NOW frame, copied out of the radio's callback.
struct RxItem {
  SensorPacket packet;
  uint8_t      mac[6];
  int8_t       rssi;
  uint32_t     rxMs;   // millis() when it arrived
};

// One row for public.readings: a node's packet plus the gateway's own turbidity.
struct Reading {
  SensorPacket packet;
  float        turbidity_v;
  int8_t       water_ok;     // as in GatewaySensors: 1 / 0 / -1 unknown (uploaded as NULL)
  int8_t       rssi;
  uint32_t     rxMs;          // millis() when it arrived (only meaningful in this boot)
  uint32_t     measuredUnix;  // UTC seconds when it arrived, 0 = clock not synced yet (E4)
};

// The gateway's own sensors, newest values. sensing overwrites, everyone else peeks.
struct GatewaySensors {
  float    turbidity_v = NAN;
  float    water_v     = NAN;  // raw strip voltage, for tuning REACHED_VOLTS
  int8_t   water_ok    = -1;   // 1 = below the turbidity sensor's danger line, 0 = reached it,
                               // -1 = unknown (strip not read yet)
  uint32_t atMs        = 0;    // millis() of this reading
};

// ---------------------------------------------------------------- Feeding (meal.cpp)
// The feeder serves one tank, so meals are judged on one node's water. Other nodes
// are still received and uploaded; they just don't gate this feeder.
constexpr uint8_t FEED_NODE_ID = 1;

// Newest packet from FEED_NODE_ID, as ingest accepted it.
struct NodeLatest {
  SensorPacket packet;
  uint32_t     rxMs;  // millis() when it arrived
};

// Valid node_id values are 0 .. MAX_NODES-1 (ingest's duplicate filter and the AI index by it).
constexpr uint8_t MAX_NODES = 8;

// ---------------------------------------------------------------- AI (ai.cpp)
// Two sources for the meal check's AI verdict; console "ai edge" / "ai laptop" picks one
// (saved in NVS, default edge). Both always run, so they can be compared side by side.
//   edge   (E7) the Isolation Forest runs on this board: ingest feeds every accepted
//          reading in, and each finished minute is scored right here (ai.cpp, ai_core.h).
//   laptop (backup) ai/predict.py writes ai_results; network fetches the newest laptop row.

// One on-board verdict: made when a node's minute ends (the first reading of the next one).
struct EdgeAiResult {
  uint8_t  node_id;
  uint32_t minuteUnix;    // start of the scored minute, UTC seconds
  float    score;         // NAN = not scored (see why)
  uint8_t  used;          // complete minutes in its 10-minute window
  float    dataAgeS;      // seconds from the newest complete reading to this verdict
  char     status[12];    // "normal" / "anomaly" / "unavailable" (as ai/predict.py)
  char     why[48];       // reason when unavailable
  uint32_t madeMs;        // millis() when scored: the meal check refuses one older than 120 s
  uint32_t madeUnix;      // UTC seconds when scored (ai_results.created_at)
  uint32_t scoreUs;       // how long the minute's features + 200 trees took
};

void aiSetup();                         // before the tasks: NVS source + boot self-test
void aiAddReading(const Reading& r);    // ingest only, for every accepted reading

// Warm start: after a reboot the 10-minute history would be empty (~9 min of "unavailable").
// The rows are still in the cloud, so the network task fetches the last 11 minutes of
// readings once and replays them through the same per-minute code. Readings that arrive
// meanwhile wait in ai.cpp and are replayed after them (no gaps, no doubles). No cloud
// within AI_RESTORE_WAIT_MS = start from empty, as before.
struct AiRow {
  uint8_t  node_id;
  uint32_t unix;          // measured_at, UTC seconds
  float    raw[4];        // temp, pH, TDS, turbidity as the cloud stores them (NAN = NULL)
};
constexpr int      AI_RESTORE_MAX_ROWS = 400;     // 11 min x 12 rows x 3 nodes fits
constexpr uint32_t AI_RESTORE_WAIT_MS  = 120000;
bool     aiRestoreWanted();                       // network: still waiting for the rows?
uint32_t aiRestoreSince(uint32_t nowUnix);        // network: fetch rows measured from here on
void     aiRestore(const AiRow* rows, int n);     // network: rows oldest first; n < 0 = failed for good
bool aiUseEdge();                    // true = the meal check uses the on-board verdict
void aiSetSource(bool edge);            // console "ai edge" / "ai laptop" (saved in NVS)
void aiPrintStatus();                   // console "ai"
const char* aiModelName();              // "v4-esp32": ai_results.model for on-board rows
float aiThreshold();

// Newest row of public.ai_results from the laptop (ai/predict.py) for FEED_NODE_ID,
// as the network task fetched it. Only used when the AI source is "laptop".
struct AiVerdict {
  bool     fetched     = false;  // false = request failed (no WiFi, not logged in, HTTP error)
  char     status[12]  = "";     // "normal" / "anomaly" / "unavailable"; "" = no row at all
  uint32_t createdUnix = 0;      // created_at in UTC seconds, 0 = unknown
  char     error[48]   = "";     // why fetched is false
};

// One row for public.alerts (supabase/alerts.sql). A database trigger posts every new row
// to Discord, so the webhook URL never lives on the board.
struct Alert {
  uint8_t  node_id;        // 0 = about the gateway / the whole tank (uploaded as NULL)
  char     kind[20];       // meal_skipped, meal_missed, meal_done, stop, water_level, ...
  char     severity[9];    // "info" / "warn" / "critical" (the table's check constraint)
  char     title[72];
  char     detail[200];
  uint32_t raisedUnix;     // UTC seconds when raised, 0 = no clock yet (database now() is used)
};

constexpr UBaseType_t RX_QUEUE_LEN     = 16;
constexpr UBaseType_t UPLOAD_QUEUE_LEN = 16;
constexpr UBaseType_t ALERT_QUEUE_LEN  = 8;
constexpr UBaseType_t AI_QUEUE_LEN     = 8;

extern QueueHandle_t rxQueue;      // ESP-NOW callback -> ingest   (RxItem)
extern QueueHandle_t uploadQueue;  // ingest -> network            (Reading)
extern QueueHandle_t gwBox;        // sensing -> anyone: length-1 mailbox (GatewaySensors)
extern QueueHandle_t nodeBox;      // ingest -> control: length-1 mailbox (NodeLatest)
extern QueueHandle_t aiBox;        // network -> control: length-1 mailbox (AiVerdict, laptop)
extern QueueHandle_t edgeAiBox;    // ingest -> control: length-1 mailbox (EdgeAiResult, feed node)
extern QueueHandle_t aiQueue;      // ingest -> network: on-board verdicts for ai_results (EdgeAiResult)
extern QueueHandle_t alertQueue;   // any task -> network          (Alert)
extern QueueHandle_t schedBox;     // console -> control: length-1 mailbox (char[SCHED_TEXT_LEN])

// ---- OTA firmware update (E6), ota.cpp ----
// Bump FW_VERSION before an OTA demo: the gateway prints it at boot and in its OTA alert.
constexpr char FW_VERSION[] = "gw-2026-12-06";
void otaReportBoot();  // setup(): print the version, alert if this boot came from an OTA
void otaPoll();        // networkTask, every pass: start / serve ArduinoOTA

// Queues an alert for the caretaker (Discord via public.alerts). Any task may call it, never
// an ISR. Never blocks: if the queue is full the alert is printed and dropped. `fmt` is the
// detail text (printf style). network.cpp sends it; if the cloud is down it is retried
// from RAM only (alerts are not put in the flash outbox, so a reboot loses them).
void raiseAlert(uint8_t nodeId, const char* kind, const char* severity, const char* title,
                const char* fmt, ...) __attribute__((format(printf, 5, 6)));

// ---------------------------------------------------------------- Event group
// Commands: set by whoever asks, cleared by control once it has handled them.
constexpr EventBits_t CMD_STOP   = BIT0;  // stop button ISR (E2), console "stop"
constexpr EventBits_t CMD_MEAL   = BIT1;  // console "meal": one meal now (the schedule runs inside control)
constexpr EventBits_t CMD_RESUME = BIT2;  // caretaker re-enables auto-feeding, console "resume"
constexpr EventBits_t CMD_TEST_FEED = BIT3;  // console "feed": one portion by hand, to tune the servo
constexpr EventBits_t CMD_CHECK  = BIT4;  // console "check": run the meal checks, never feed
constexpr EventBits_t CMD_SCHED  = BIT6;  // console "sched ...": new text waits in schedBox
constexpr EventBits_t CMD_MASK   = CMD_STOP | CMD_MEAL | CMD_RESUME | CMD_TEST_FEED | CMD_CHECK | CMD_SCHED;

// Request / reply between control and network (not commands, so not in CMD_MASK).
constexpr EventBits_t REQ_AI_FETCH   = BIT5;   // control: "fetch the newest AI verdict"
constexpr EventBits_t EVT_AI_FETCHED = BIT13;  // network: "the answer is in aiBox"

// State: set and cleared only by the task named, read by anyone.
constexpr EventBits_t ST_WIFI_UP      = BIT8;   // network
constexpr EventBits_t ST_CLOUD_OK     = BIT9;   // network: the last insert succeeded
constexpr EventBits_t ST_SERVO_MOVING = BIT10;  // control: sensing skips the ADC meanwhile
constexpr EventBits_t ST_MAINTENANCE  = BIT11;  // OTA (E6), console "maint": no feeding
constexpr EventBits_t ST_FEED_PAUSED  = BIT12;  // control: waits for a human to re-enable

extern EventGroupHandle_t events;

// ---------------------------------------------------------------- Shared helpers
extern uint32_t gatewayBootId;  // NVS boot counter (simulated nodes use it as their boot_id)
extern volatile bool watchSensors;  // sensing.cpp: console "watch" toggles the live sensor print

// Meal checks and the meal record (meal.cpp). Only controlTask calls these, except
// selectFish() / currentFish(), which the console uses too.
struct FishProfile {
  const char* key;        // console name: "betta", "guppy"
  const char* name;
  float tempMin, tempMax; // deg C
  float phMin,   phMax;
};
const FishProfile& currentFish();
bool selectFish(const char* key);  // saved in NVS; false = unknown name
void printFishList();

// Runs and prints every check; true = all passed. The failed ones, with their details,
// are written to `failed` ("pH: 8.10, OUT of range 6.0-7.5; AI: ...") for the alert.
bool mealChecksPass(char* failed, size_t n);
uint32_t mealRecordStart();        // meal_id + "feeding" to NVS BEFORE the servo; 0 = NVS failed
void mealRecordEnd(uint32_t id, bool finished);  // "done" or "interrupted"
uint32_t mealRecordSkipped(const char* why);     // returns the skipped meal's id
uint32_t mealBootCheck();          // after a reboot: id of a meal cut off mid-portion, else 0

// Meal schedule (schedule.cpp). Only controlTask calls these. Times are local (Thailand)
// wall-clock times, judged on the NTP clock, so nothing runs until the clock has synced.
constexpr size_t SCHED_TEXT_LEN = 48;           // console text passed through schedBox
constexpr int32_t LOCAL_UTC_OFFSET_S = 7 * 3600; // Asia/Bangkok, no daylight saving
enum class SlotDue : uint8_t { NONE, DUE, MISSED };
void scheduleLoad();                        // at boot, from NVS
void scheduleCommand(const char* text);     // "" = print, "08:00 18:00" = set, "off" = clear
// Newest meal time that has not been handled yet: DUE if it is at most SCHED_GRACE_S old,
// MISSED if older (the gateway was off, or had no clock). *slotUnix = that meal time (UTC),
// *label = "08:00". The caller must call scheduleHandled() for it either way.
SlotDue scheduleCheck(uint32_t nowUnix, uint32_t* slotUnix, char* label, size_t n);
void scheduleHandled(uint32_t slotUnix);    // saved in NVS: never run or report it twice
void schedulePrint();
void savePaused(bool paused, const char* why);   // the pause survives a reboot
bool loadPaused(char* why, size_t n);

bool startEspNow();    // ingest.cpp
void stopButtonSetup(); // control.cpp: BOOT button -> ISR -> CMD_STOP (E2), after `events` exists
void networkSetup();   // network.cpp: TLS trust store + outbox, before networkTask starts

// Outbox (E4, buffer.cpp): readings kept in internal flash (LittleFS) while the cloud is
// unreachable, re-sent oldest first once it is back. Only the network task calls these,
// except outboxCount(), which anyone may read.
bool     outboxSetup();                  // mount LittleFS, count what a previous boot left
bool     outboxPush(const Reading& r);   // false = full or flash error (reading is lost)
bool     outboxPeek(Reading& r, uint32_t& gwBoot);  // oldest row not yet sent
void     outboxPop();                    // the row outboxPeek() returned is done
uint32_t outboxCount();                  // rows waiting

// UTC seconds from NTP, or 0 while the clock has not been synced (after boot, or with no
// internet since boot). 1700000000 = Nov 2023: anything earlier is the unsynced default.
#include <time.h>
inline uint32_t unixNow() {
  time_t t = time(nullptr);
  return t > 1700000000 ? (uint32_t)t : 0;
}

// "rx node1 boot=123 seq=45 (-50 dBm)": the start of every per-packet log line.
inline void describePacket(char* out, size_t n, const SensorPacket& p, int8_t rssi) {
  snprintf(out, n, "rx node%u boot=%lu seq=%lu (%d dBm)", p.node_id,
           (unsigned long)p.boot_id, (unsigned long)p.seq, rssi);
}
