// On-board AI core (E7): per-minute averages, the 12 features of ai/train.py and the
// Isolation Forest score, computed the way pandas + scikit-learn compute them on the laptop.
// Plain C++ (no Arduino, no FreeRTOS), so the same code can also be compiled on a PC and
// checked against Python on real data. ai.cpp is the only firmware file that includes it.
//
// Data flow for one node:
//   reading (5 s) -> rounded like the cloud row -> summed into its UTC minute
//   next minute starts -> the finished minute closes: average of each sensor
//     every sensor had a value -> kept in the 10-minute history, then features + score
//     a sensor had none         -> dropped, like pandas resample().mean().dropna()
#pragma once
#include <math.h>
#include <stdint.h>
#include "ai_model.h"

namespace aicore {

constexpr int SENSORS = 4;   // t, p, tds, tu: train.py COLS
constexpr int WINDOW  = 10;  // minutes: train.py rolling("10min")

// The model was trained on cloud rows, which network.cpp putReal() rounds: temp and pH to
// 2 decimals, TDS to whole ppm, turbidity to 3 decimals. Round the same way here.
constexpr float CLOUD_SCALE[SENSORS] = {100.0f, 100.0f, 1.0f, 1000.0f};

inline float cloudRound(float v, float scale) {
  return (isnan(v) || isinf(v)) ? NAN : roundf(v * scale) / scale;
}

struct Minute {
  uint32_t key;               // UTC minutes since 1970 (unix / 60)
  double   mean[SENSORS];
};

struct NodeAi {
  bool     open = false;      // a minute is being collected
  uint32_t key  = 0;          // which one
  double   sum[SENSORS] = {};
  uint16_t cnt[SENSORS] = {};
  Minute   hist[WINDOW];      // completed minutes inside the window, oldest first
  uint8_t  nHist = 0;
  uint32_t lastCompleteUnix = 0;  // newest reading that had all four values
};

// What closing a minute produced.
struct Closed {
  uint32_t key;               // the minute that just ended
  bool     complete;          // every sensor had at least one value in it
  uint8_t  used;              // completed minutes in the 10-minute window ending at key
  float    score;             // NAN = not scored (incomplete, or used < AI_MIN_MINUTES)
  float    x[AI_FEATURES];    // the feature row that was scored (valid when score is)
  uint32_t newestComplete;    // UTC seconds of the newest reading with all four values, 0 = none
};

// Isolation Forest score for one feature row: the same number as -model.score_samples(x).
// Each tree is walked from its root: go left (the next node) if x[feat] <= val, else right.
// The leaf's value is that tree's path length; the score turns the total into 0..1.
inline float score(const float x[AI_FEATURES]) {
  for (int i = 0; i < AI_FEATURES; i++) if (isnan(x[i])) return NAN;
  double depth = 0;
  for (int t = 0; t < AI_TREES; t++) {
    const uint32_t root = AI_ROOT[t];
    uint32_t n = root;
    for (int step = 0; AI_FEAT[n] != AI_LEAF; step++) {
      if (step > 64) return NAN;  // a damaged table can't loop forever (real depth is <= 8)
      n = (x[AI_FEAT[n]] <= AI_VAL[n]) ? n + 1 : root + AI_RIGHT[n];
    }
    depth += AI_VAL[n];
  }
  return (float)pow(2.0, -depth / AI_DENOM);
}

// train.py features() for the newest completed minute, over the minutes in a.hist:
//   t                  the minute's own temperature
//   t_m                its 10-minute mean
//   t_s, p_s, tds_s    10-minute sample standard deviation (n - 1, as pandas)
//   t_d, p_d, tds_d    the minute minus its 10-minute mean
// pH level and turbidity are NOT in the model: the fish profile judges the pH range and
// meal.cpp's turbidity rule (< 2.0 V) judges cloudy water. Turbidity is still averaged per
// minute because train.py drops a minute with any sensor missing, and so must this.
// If train.py changes, ai/export_model.py refuses to export until this is changed too.
inline void features(const NodeAi& a, float x[AI_FEATURES]) {
  const int n = a.nHist;
  const double* cur = a.hist[n - 1].mean;
  double mean[SENSORS], sd[SENSORS];
  for (int s = 0; s < SENSORS; s++) {
    double sum = 0;
    for (int i = 0; i < n; i++) sum += a.hist[i].mean[s];
    mean[s] = sum / n;
    double sq = 0;
    for (int i = 0; i < n; i++) { double d = a.hist[i].mean[s] - mean[s]; sq += d * d; }
    sd[s] = n > 1 ? sqrt(sq / (n - 1)) : NAN;
  }
  const double row[AI_FEATURES] = {cur[0], mean[0], sd[0], sd[1], sd[2],
                                   cur[0] - mean[0], cur[1] - mean[1], cur[2] - mean[2]};
  for (int i = 0; i < AI_FEATURES; i++) x[i] = (float)row[i];
}

inline void closeMinute(NodeAi& a, Closed* out) {
  Closed c{};
  c.key = a.key;
  c.score = NAN;
  c.newestComplete = a.lastCompleteUnix;  // before the reading that closed this minute
  c.complete = true;
  for (int s = 0; s < SENSORS; s++) c.complete &= a.cnt[s] > 0;
  if (c.complete) {
    Minute m;
    m.key = a.key;
    for (int s = 0; s < SENSORS; s++) m.mean[s] = a.sum[s] / a.cnt[s];
    // Keep only minutes in the window that ends at this one: (key - 10, key].
    uint8_t keep = 0;
    for (uint8_t i = 0; i < a.nHist; i++) {
      if (a.hist[i].key + WINDOW > m.key) a.hist[keep++] = a.hist[i];
    }
    a.nHist = keep;
    a.hist[a.nHist++] = m;  // at most 9 older ones survive, so this always fits
    c.used = a.nHist;
    if (c.used >= AI_MIN_MINUTES) {
      features(a, c.x);
      c.score = score(c.x);
    }
  }
  a.open = false;
  *out = c;
}

// Feeds one reading: UTC seconds + temp, pH, TDS, turbidity (NAN = missing). Returns true
// when this reading started a new minute, so the previous one closed; *out says how it went.
inline bool add(NodeAi& a, uint32_t unix, const float raw[SENSORS], Closed* out) {
  const uint32_t key = unix / 60;
  bool closed = false;
  if (a.open && key < a.key) a = NodeAi{};  // clock stepped back: start the history again
  if (a.open && key != a.key) { closeMinute(a, out); closed = true; }
  if (!a.open) {
    a.open = true;
    a.key  = key;
    for (int s = 0; s < SENSORS; s++) { a.sum[s] = 0; a.cnt[s] = 0; }
  }
  bool all = true;
  for (int s = 0; s < SENSORS; s++) {
    float v = cloudRound(raw[s], CLOUD_SCALE[s]);
    if (isnan(v)) { all = false; continue; }
    a.sum[s] += v;  // pandas skips missing values per column
    a.cnt[s]++;
  }
  if (all) a.lastCompleteUnix = unix;
  return closed;
}

}  // namespace aicore
