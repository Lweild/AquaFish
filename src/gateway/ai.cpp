// On-board AI (E7): the Isolation Forest trained on the laptop (ai/train.py), exported to
// ai_model.h (ai/export_model.py) and scored on this ESP32 by ai_core.h.
//
//   ingest --aiAddReading()--> per-node minutes --(a minute ends)--> score --> verdict
//     verdict for FEED_NODE_ID --> edgeAiBox (mailbox) --> meal check (meal.cpp)
//     every verdict            --> aiQueue --> network --> public.ai_results (model "v3-esp32")
//
// Verdict rule = ai/predict.py decide(): "unavailable" if the self-test failed, the minute had
// a sensor with no value, the 10-minute window had fewer than AI_MIN_MINUTES complete minutes,
// or the newest complete reading was over 60 s old; else score > threshold = "anomaly".
// The meal check also refuses a verdict older than 120 s, so if readings stop, so does feeding.
//
// The laptop (ai/predict.py) is the backup: console "ai laptop" makes the meal check use its
// ai_results rows instead, "ai edge" switches back. Saved in NVS.
//
// Only ingest calls aiAddReading(), so the per-node state needs no lock. The console reads
// the newest verdicts through a short critical section.
#include "gateway.h"
#include <Preferences.h>
#include <atomic>
#include "ai_core.h"

constexpr float AI_FRESH_S = 60;  // as ai/predict.py FRESH_S and the dashboard

static aicore::NodeAi    nodeAi[MAX_NODES];       // ingest only
static EdgeAiResult      latest[MAX_NODES];       // newest verdict per node, for the console
static bool              haveLatest[MAX_NODES] = {};
static portMUX_TYPE      latestLock = portMUX_INITIALIZER_UNLOCKED;
static std::atomic<bool> useEdge{true};
static bool              selfTestOk = false;      // written once in aiSetup(), before the tasks
static float             selfTestDiff = NAN;
static uint32_t          selfTestUs = 0;

const char* aiModelName() {
  static char name[24];
  if (!name[0]) snprintf(name, sizeof(name), "%s-esp32", AI_MODEL_VER);
  return name;
}

float aiThreshold() { return AI_THR; }
bool  aiUseEdge() { return useEdge; }

void aiSetSource(bool edge) {
  useEdge = edge;
  Preferences p;
  p.begin("ai", false);
  p.putBool("edge", edge);
  p.end();
  Serial.printf("ai: meal check now uses the %s\n",
                edge ? "ON-BOARD model (E7)" : "LAPTOP model (ai/predict.py -> ai_results)");
}

// Scores the rows ai/export_model.py stored with scikit-learn's own answers. A mismatch
// (damaged flash, wrong export) makes every on-board verdict "unavailable": fail safe.
void aiSetup() {
  Preferences p;
  p.begin("ai", true);
  useEdge = p.getBool("edge", true);
  p.end();

  float worst = 0;
  uint32_t t0 = micros();
  for (int i = 0; i < AI_TEST_N; i++) {
    float d = fabsf(aicore::score(AI_TEST_X[i]) - (float)AI_TEST_SCORE[i]);
    if (!(d <= worst)) worst = d;  // also catches NAN
  }
  selfTestUs   = (micros() - t0) / AI_TEST_N;
  selfTestDiff = worst;
  selfTestOk   = worst <= 1e-5f;
  Serial.printf("ai: model %s, %d trees, threshold %.3f | self-test %s: %d rows vs scikit-learn, "
                "max diff %.1e, %lu us per score | meal check uses the %s model\n",
                aiModelName(), AI_TREES, AI_THR, selfTestOk ? "PASSED" : "FAILED", AI_TEST_N,
                selfTestDiff, (unsigned long)selfTestUs, useEdge ? "on-board" : "laptop");
}

// "unavailable" with its reason, or "normal" / "anomaly".
static void judge(EdgeAiResult& v, const aicore::Closed& c) {
  const char* why = nullptr;
  char buf[sizeof(v.why)];
  if (!selfTestOk)              why = "on-board self-test failed at boot";
  else if (!c.complete)         why = "a sensor sent no value that minute";
  else if (c.used < AI_MIN_MINUTES) {
    snprintf(buf, sizeof(buf), "only %u of 10 minutes of data (needs %d)", c.used, AI_MIN_MINUTES);
    why = buf;
  } else if (isnan(c.score))    why = "score could not be computed";
  else if (v.dataAgeS > AI_FRESH_S) {
    snprintf(buf, sizeof(buf), "newest complete reading %.0f s old", v.dataAgeS);
    why = buf;
  }
  if (why) {
    snprintf(v.status, sizeof(v.status), "unavailable");
    snprintf(v.why, sizeof(v.why), "%s", why);
  } else {
    snprintf(v.status, sizeof(v.status), "%s", c.score > AI_THR ? "anomaly" : "normal");
  }
}

void aiAddReading(const Reading& r) {
  const uint8_t id = r.packet.node_id;
  // Minutes are UTC minutes, like the cloud rows the model was trained on, so no NTP time =
  // no AI yet. Once synced, the clock keeps running through WiFi or internet outages.
  if (id >= MAX_NODES || !r.measuredUnix) return;
  const float raw[aicore::SENSORS] = {r.packet.temp_c, r.packet.ph, r.packet.tds_ppm, r.turbidity_v};
  aicore::Closed c;
  uint32_t t0 = micros();
  if (!aicore::add(nodeAi[id], r.measuredUnix, raw, &c)) return;  // same minute: nothing to judge

  EdgeAiResult v{};
  v.node_id    = id;
  v.minuteUnix = c.key * 60;
  v.score      = c.score;
  v.used       = c.used;
  v.dataAgeS   = c.newestComplete ? (float)(r.measuredUnix - c.newestComplete) : 1e9f;
  judge(v, c);
  v.scoreUs    = micros() - t0;
  v.madeMs     = millis();
  v.madeUnix   = r.measuredUnix;

  if (id == FEED_NODE_ID) xQueueOverwrite(edgeAiBox, &v);
  xQueueSend(aiQueue, &v, 0);  // full (cloud down) = this one just isn't uploaded
  taskENTER_CRITICAL(&latestLock);
  latest[id] = v;
  haveLatest[id] = true;
  taskEXIT_CRITICAL(&latestLock);

  time_t local = v.minuteUnix + LOCAL_UTC_OFFSET_S;
  struct tm t;
  gmtime_r(&local, &t);
  Serial.printf("ai: node%u %02d:%02d %-11s score %.3f (thr %.3f), %u/10 min, %lu us%s%s\n", id,
                t.tm_hour, t.tm_min, v.status, v.score, AI_THR, v.used, (unsigned long)v.scoreUs,
                v.why[0] ? " | " : "", v.why);
}

void aiPrintStatus() {
  Serial.printf("ai: meal check uses the %s model | on-board %s, %d trees, thr %.3f, self-test %s "
                "(max diff %.1e, %lu us per score)\n",
                useEdge ? "ON-BOARD" : "LAPTOP", aiModelName(), AI_TREES, AI_THR,
                selfTestOk ? "passed" : "FAILED", selfTestDiff, (unsigned long)selfTestUs);
  bool any = false;
  for (uint8_t id = 0; id < MAX_NODES; id++) {
    EdgeAiResult v;
    taskENTER_CRITICAL(&latestLock);
    bool have = haveLatest[id];
    if (have) v = latest[id];
    taskEXIT_CRITICAL(&latestLock);
    if (!have) continue;
    any = true;
    Serial.printf("  node%u: %s, score %.3f, %u/10 min, %lu s ago%s%s\n", id, v.status, v.score, v.used,
                  (unsigned long)((millis() - v.madeMs) / 1000), v.why[0] ? " | " : "", v.why);
  }
  if (!any) Serial.println("  no on-board verdict yet: needs NTP time and 8 complete minutes per node");
  Serial.println("  \"ai edge\" / \"ai laptop\" picks which verdict the meal check uses");
}
