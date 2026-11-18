// Bench test: E-201-C pH probe + module (analog output pin "Po").
// Wiring: V+ -> 5V, G -> GND, Po -> 10k -> GPIO32, GPIO32 -> 20k -> GND
// Expect: about 2.5 V near pH 7. Voltage goes UP in acid, DOWN in base.
// The pH number below is a rough guess until calibrated with buffer solutions.
#include <Arduino.h>
#include "pins.h"
#include "adc_util.h"

// Uncalibrated defaults for this module type. Replace after calibration.
constexpr float VOLTS_AT_PH7   = 2.50f;
constexpr float VOLTS_PER_PH   = 0.18f;

void setup() {
  Serial.begin(115200);
  Serial.println("\n[test_ph] start");
}

void loop() {
  float volts = readSensorVolts(PIN_PH, DIVIDER_RATIO);
  float ph = 7.0f + (VOLTS_AT_PH7 - volts) / VOLTS_PER_PH;
  Serial.printf("ph: %.3f V  ->  pH %.2f (uncalibrated)\n", volts, ph);
  delay(1000);
}
