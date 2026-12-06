// Meal checks and the meal record. Called only from controlTask (control.cpp), which
// decides what to do with the answer; this file never moves the servo.
//
// A meal goes ahead only if EVERY check passes (CLAUDE.md "Feeding logic"):
//   1. fresh data     newest packet from the feed node is at most 60 s old (as the dashboard)
//   2. temperature    inside the selected fish profile
//   3. pH             inside the selected fish profile
//   4. water level    below the danger line under the turbidity sensor
//   4b. turbidity     at least TURBIDITY_MIN_V: lower = very cloudy water (team rule; the
//                     sensor's output wanders with the gateway's 5 V supply, so the AI no
//                     longer looks at turbidity at all)
//   5. AI             newest verdict for the node is "normal" and at most 120 s old: the
//                     on-board model's (E7, ai.cpp), or with "ai laptop" the newest laptop
//                     row in ai_results (ai/predict.py), the backup
// "No value" is never a pass: a missing reading is "insufficient data", which fails.
// EC (TDS) is trend-only, so it is not checked here (the AI sees its sudden changes).
//
// The meal record lives in NVS (internal flash, Preferences). It is written BEFORE the
// servo moves, so after a power loss the gateway knows a portion may be half-done and
// waits for a person instead of repeating or making up the meal.
#include "gateway.h"
#include <Preferences.h>
#include <atomic>

// ---------------------------------------------------------------- Fish profiles
// Same ranges as the dashboard (dashboard/js/state.js, P). Change both together.
// Betta only (guppy dropped to save time). A guppy index left in NVS falls back to betta.
static const FishProfile FISH[] = {
  {"betta", "Betta", 24.0f, 30.0f, 6.0f, 7.5f},
};
constexpr uint8_t FISH_COUNT = sizeof(FISH) / sizeof(FISH[0]);

// Written by the console, read by control: one byte, so an atomic is enough.
static std::atomic<uint8_t> fishIdx{0};
static bool fishLoaded = false;

static const char* NVS_NS = "meal";  // keys: fish, meal_id, state, paused, why

const FishProfile& currentFish() {
  if (!fishLoaded) {
    Preferences p;
    p.begin(NVS_NS, true);
    uint8_t i = p.getUChar("fish", 0);
    p.end();
    fishIdx    = i < FISH_COUNT ? i : 0;
    fishLoaded = true;
  }
  return FISH[fishIdx];
}

bool selectFish(const char* key) {
  for (uint8_t i = 0; i < FISH_COUNT; i++) {
    if (strcmp(key, FISH[i].key) != 0) continue;
    Preferences p;
    p.begin(NVS_NS, false);
    p.putUChar("fish", i);
    p.end();
    fishIdx    = i;
    fishLoaded = true;
    return true;
  }
  return false;
}

void printFishList() {
  const FishProfile& cur = currentFish();
  for (const auto& f : FISH) {
    Serial.printf("%s %-6s temp %.1f-%.1f C, pH %.1f-%.1f\n", &f == &cur ? "*" : " ", f.key,
                  f.tempMin, f.tempMax, f.phMin, f.phMax);
  }
}

// ---------------------------------------------------------------- Check helpers
constexpr uint32_t DATA_MAX_AGE_MS   = 60000;  // as the dashboard's "fresh" rule
constexpr uint32_t GW_MAX_AGE_MS     = 5000;   // sensing writes every second
constexpr float    TURBIDITY_MIN_V   = 2.0f;   // below = very cloudy (clear water reads ~2.3-2.6 V)
constexpr int32_t  AI_MAX_AGE_S      = 120;    // gateway rule in CLAUDE.md / ai/predict.py
constexpr int32_t  AI_CLOCK_SLACK_S  = 30;     // created_at may look a little in the future
constexpr uint32_t AI_FETCH_WAIT_MS  = 25000;  // network may be inside a 10 s HTTP timeout

// While mealChecksPass() runs: where failed checks are collected for the caretaker alert.
static char*  failOut = nullptr;
static size_t failLen = 0;

static bool report(const char* name, bool ok, const char* detail) {
  Serial.printf("  [%s] %-12s %s\n", ok ? " OK " : "FAIL", name, detail);
  if (!ok && failOut) {
    size_t used = strlen(failOut);
    if (used < failLen) snprintf(failOut + used, failLen - used, "%s%s: %s", used ? "; " : "", name, detail);
  }
  return ok;
}

// Range check with the profile's three answers: in range / out of range / insufficient data.
static bool checkRange(const char* name, float v, float lo, float hi, const char* unit) {
  char d[72];
  if (isnan(v)) {
    snprintf(d, sizeof(d), "insufficient data (no reading)");
    return report(name, false, d);
  }
  bool in = v >= lo && v <= hi;
  snprintf(d, sizeof(d), "%.2f%s, %s %.1f-%.1f", v, unit, in ? "in measured range" : "OUT of range", lo, hi);
  return report(name, in, d);
}

// Asks the network task (the only one allowed to use HTTPS) for the newest verdict and
// waits for its answer. Returns false if STOP arrived meanwhile (the caller abandons the meal).
static bool fetchAiVerdict(AiVerdict& v) {
  xEventGroupClearBits(events, EVT_AI_FETCHED);
  xEventGroupSetBits(events, REQ_AI_FETCH);
  EventBits_t b = xEventGroupWaitBits(events, EVT_AI_FETCHED | CMD_STOP, pdFALSE, pdFALSE,
                                      pdMS_TO_TICKS(AI_FETCH_WAIT_MS));
  if (b & CMD_STOP) return false;  // left set: controlTask's loop handles the stop
  if (b & EVT_AI_FETCHED) {
    xEventGroupClearBits(events, EVT_AI_FETCHED);
    if (xQueuePeek(aiBox, &v, 0) == pdTRUE) return true;
  }
  xEventGroupClearBits(events, REQ_AI_FETCH);  // network never got to it
  v = AiVerdict{};
  snprintf(v.error, sizeof(v.error), "network task did not answer in %lu s",
           (unsigned long)(AI_FETCH_WAIT_MS / 1000));
  return true;
}

static bool checkAi(const AiVerdict& v) {
  char d[96];
  if (!v.fetched) {
    snprintf(d, sizeof(d), "unavailable: %s", v.error);
    return report("AI", false, d);
  }
  if (!v.status[0]) return report("AI", false, "unavailable: no laptop row in ai_results (is predict.py running?)");
  uint32_t now = unixNow();
  if (!now || !v.createdUnix) return report("AI", false, "unavailable: no clock to judge its age (NTP)");
  int32_t age = (int32_t)(now - v.createdUnix);
  if (age > AI_MAX_AGE_S || age < -AI_CLOCK_SLACK_S) {
    snprintf(d, sizeof(d), "unavailable: newest verdict \"%s\" is %ld s old (max %ld)", v.status,
             (long)age, (long)AI_MAX_AGE_S);
    return report("AI", false, d);
  }
  bool ok = strcmp(v.status, "normal") == 0;
  snprintf(d, sizeof(d), "\"%s\" from the laptop, %ld s old", v.status, (long)age);
  return report("AI", ok, d);
}

// The on-board verdict (ai.cpp) for the feed node: no waiting, no network.
static bool checkEdgeAi() {
  char d[96];
  EdgeAiResult v;
  if (xQueuePeek(edgeAiBox, &v, 0) != pdTRUE) {
    return report("AI", false, "unavailable: no on-board verdict yet (needs NTP time + 8 complete minutes)");
  }
  uint32_t ageS = (millis() - v.madeMs) / 1000;
  if (ageS > (uint32_t)AI_MAX_AGE_S) {
    snprintf(d, sizeof(d), "unavailable: newest on-board verdict is %lu s old (max %ld)",
             (unsigned long)ageS, (long)AI_MAX_AGE_S);
    return report("AI", false, d);
  }
  if (strcmp(v.status, "unavailable") == 0) {
    snprintf(d, sizeof(d), "unavailable (on-board): %s", v.why);
    return report("AI", false, d);
  }
  bool ok = strcmp(v.status, "normal") == 0;
  snprintf(d, sizeof(d), "\"%s\" on-board, score %.3f (thr %.3f), %lu s old", v.status, v.score,
           aiThreshold(), (unsigned long)ageS);
  return report("AI", ok, d);
}

// ---------------------------------------------------------------- All checks
static bool runAllChecks();
bool mealChecksPass(char* failed, size_t n) {
  if (n) failed[0] = '\0';
  failOut = failed;
  failLen = n;
  bool all = runAllChecks();
  failOut = nullptr;
  return all;
}

static bool runAllChecks() {
  const FishProfile& f = currentFish();
  Serial.printf("meal checks for node%u, profile %s:\n", FEED_NODE_ID, f.name);
  bool all = true;
  char d[72];

  // 1-3: the feed node's newest packet. Every check runs even after a failure, so the
  // log (and later the caretaker's notification) shows the whole picture.
  NodeLatest n;
  bool have = xQueuePeek(nodeBox, &n, 0) == pdTRUE;
  uint32_t ageMs = have ? millis() - n.rxMs : 0;
  bool fresh = have && ageMs <= DATA_MAX_AGE_MS;
  if (!have) snprintf(d, sizeof(d), "no packet from node%u since boot", FEED_NODE_ID);
  else       snprintf(d, sizeof(d), "newest packet %lu s old (max %lu)", (unsigned long)(ageMs / 1000),
                      (unsigned long)(DATA_MAX_AGE_MS / 1000));
  all &= report("fresh data", fresh, d);
  float temp = fresh ? n.packet.temp_c : NAN;  // stale values count as no reading
  float ph   = fresh ? n.packet.ph     : NAN;
  all &= checkRange("temperature", temp, f.tempMin, f.tempMax, " C");
  all &= checkRange("pH", ph, f.phMin, f.phMax, "");

  // 4: the gateway's own water level strip.
  GatewaySensors gs;
  bool gsFresh = xQueuePeek(gwBox, &gs, 0) == pdTRUE && millis() - gs.atMs <= GW_MAX_AGE_MS;
  if (!gsFresh || gs.water_ok < 0) all &= report("water level", false, "insufficient data (strip not read)");
  else all &= report("water level", gs.water_ok == 1,
                     gs.water_ok == 1 ? "below the danger line" : "REACHED the danger line");

  // 4b: turbidity from the same gateway reading. Missing = insufficient data = fail.
  if (!gsFresh || isnan(gs.turbidity_v)) {
    all &= report("turbidity", false, "insufficient data (no reading)");
  } else {
    snprintf(d, sizeof(d), "%.3f V (%s %.1f V)", gs.turbidity_v,
             gs.turbidity_v >= TURBIDITY_MIN_V ? "at or above" : "BELOW, very cloudy:", TURBIDITY_MIN_V);
    all &= report("turbidity", gs.turbidity_v >= TURBIDITY_MIN_V, d);
  }

  // 5: AI, last because the laptop backup waits on the network.
  if (aiUseEdge()) {
    all &= checkEdgeAi();
  } else {
    AiVerdict v;
    if (!fetchAiVerdict(v)) {
      Serial.println("  stop pressed during the AI check: meal abandoned");
      report("AI", false, "not checked: stop pressed");
      return false;
    }
    all &= checkAi(v);
  }

  Serial.printf("meal checks: %s\n", all ? "ALL PASSED" : "FAILED");
  return all;
}

// ---------------------------------------------------------------- Meal record (NVS)
// state: what the newest meal got to. FEEDING is written before the servo moves and
// replaced once it stops, so finding FEEDING after a boot means power was lost mid-portion.
enum MealState : uint8_t { M_NONE = 0, M_FEEDING = 1, M_DONE = 2, M_INTERRUPTED = 3, M_SKIPPED = 4 };

static bool writeState(uint32_t id, MealState s) {
  Preferences p;
  if (!p.begin(NVS_NS, false)) return false;
  bool ok = p.putUInt("meal_id", id) == sizeof(uint32_t) && p.putUChar("state", s) == 1;
  p.end();
  return ok;
}

static uint32_t lastMealId() {
  Preferences p;
  p.begin(NVS_NS, true);
  uint32_t id = p.getUInt("meal_id", 0);
  p.end();
  return id;
}

uint32_t mealRecordStart() {
  uint32_t id = lastMealId() + 1;
  if (!writeState(id, M_FEEDING)) return 0;  // can't promise "never repeat": don't feed
  Serial.printf("meal #%lu: recorded as FEEDING in NVS, moving servo\n", (unsigned long)id);
  return id;
}

void mealRecordEnd(uint32_t id, bool finished) {
  writeState(id, finished ? M_DONE : M_INTERRUPTED);
  // A record proves only that the servo was commanded, not that food fell or was eaten.
  Serial.printf("meal #%lu: %s\n", (unsigned long)id,
                finished ? "servo portion commanded and finished" : "INTERRUPTED part-way");
}

uint32_t mealRecordSkipped(const char* why) {
  uint32_t id = lastMealId() + 1;
  writeState(id, M_SKIPPED);
  Serial.printf("meal #%lu: SKIPPED (%s)\n", (unsigned long)id, why);
  return id;
}

uint32_t mealBootCheck() {
  Preferences p;
  p.begin(NVS_NS, true);
  uint8_t s = p.getUChar("state", M_NONE);
  uint32_t id = p.getUInt("meal_id", 0);
  p.end();
  if (s != M_FEEDING) return 0;
  // Power was lost while the servo was commanded: the hopper may be half-open. Never
  // finish or repeat it; mark it interrupted and wait for a person.
  writeState(id, M_INTERRUPTED);
  savePaused(true, "power lost during a meal, inspect the feeder");
  Serial.printf("control: meal #%lu was cut off by a reboot: inspect the feeder, then \"resume\"\n",
                (unsigned long)id);
  return id;
}

// ---------------------------------------------------------------- Pause (NVS)
// Kept in flash so a reboot cannot silently re-enable feeding.
void savePaused(bool paused, const char* why) {
  Preferences p;
  p.begin(NVS_NS, false);
  p.putBool("paused", paused);
  p.putString("why", paused ? why : "");
  p.end();
}

bool loadPaused(char* why, size_t n) {
  Preferences p;
  p.begin(NVS_NS, true);
  bool paused = p.getBool("paused", false);
  String w = p.getString("why", "");
  p.end();
  snprintf(why, n, "%s", w.c_str());
  return paused;
}
