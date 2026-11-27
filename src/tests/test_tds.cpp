// Bench test: TDS Meter V1.0.
// Wiring: red -> 3.3V, black -> GND, yellow (A) -> GPIO33 / D33 (no divider)
// Expect: probe in air = ~0 ppm. Tap water = roughly 50-300 ppm.
//         Add a pinch of salt = ppm jumps up.
#include <Arduino.h>
#include "pins.h"
#include "adc_util.h"

// No temperature probe in this test, so assume 25 C.
constexpr float WATER_TEMP_C = 25.0f;

void setup() {
  Serial.begin(115200);
  Serial.println("\n[test_tds] start");
}

void loop() {
  float volts = readSensorVolts(PIN_TDS);

  // Temperature compensation, then the DFRobot reference curve (EC -> ppm, k = 0.5).
  float compensated = volts / (1.0f + 0.02f * (WATER_TEMP_C - 25.0f));
  float ppm = (133.42f * compensated * compensated * compensated
             - 255.86f * compensated * compensated
             + 857.39f * compensated) * 0.5f;

  Serial.printf("tds: %.3f V  ->  %.0f ppm (uncalibrated)\n", volts, ppm);
  delay(1000);
}
