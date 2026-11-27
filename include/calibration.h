// Sensor conversions (volts -> units), shared by the node firmware.
// The numbers started as copies of src/tests/test_ph.cpp and test_tds.cpp.
// After calibrating with buffer solutions, change them HERE, and point the bench
// tests at this header too, so the test and the real firmware always agree.
#pragma once
#include <math.h>

// ---- pH: E-201-C module (Po output, after undoing the divider) ----
// Uncalibrated defaults for this module type: about 2.5 V at pH 7,
// voltage goes UP in acid and DOWN in base.
constexpr float PH_VOLTS_AT_7  = 2.50f;
constexpr float PH_VOLTS_PER_PH = 0.18f;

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
