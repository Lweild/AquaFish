// Sensor conversions (volts -> units), shared by the node firmware.
// The numbers started as copies of src/tests/test_ph.cpp and test_tds.cpp.
// After calibrating with buffer solutions, change them HERE, and point the bench
// tests at this header too, so the test and the real firmware always agree.
#pragma once
#include <math.h>

// ---- pH: E-201-C module (Po output, after undoing the divider) ----
// Voltage goes UP in acid and DOWN in base.
// One-point (offset only) calibration, 2026-12-04: probe settled in tap water at
// about 1.88 V (dashboard showed pH ~10.44 with the old 2.50 V default).
// Tap water is not a buffer; we take it as PH_CAL_PH. Redo this with pH 7 / pH 4
// buffer solutions if we get them: that fixes the slope too.
constexpr float PH_CAL_VOLTS    = 1.88f;  // measured Po (after divider) in the reference water
constexpr float PH_CAL_PH       = 7.0f;   // pH we assume that water has
constexpr float PH_VOLTS_PER_PH = 0.18f;  // slope: module default, not yet measured
constexpr float PH_VOLTS_AT_7   = PH_CAL_VOLTS + (PH_CAL_PH - 7.0f) * PH_VOLTS_PER_PH;

inline float phFromVolts(float volts) {
  return 7.0f + (PH_VOLTS_AT_7 - volts) / PH_VOLTS_PER_PH;
}

// ---- TDS Meter V1.0 (powered at 3.3 V, read directly) ----
// Temperature compensation to 25 C, then the DFRobot reference curve (EC -> ppm, k = 0.5).
// Pass NAN as tempC when the temperature probe failed: 25 C is assumed then.
inline float tdsFromVolts(float volts, float tempC) {
  if (isnan(tempC)) tempC = 25.0f;
  float v = volts / (1.0f + 0.02f * (tempC - 25.0f));
  return (133.42f * v * v * v - 255.86f * v * v + 857.39f * v) * 0.5f;
}
