// Bench test: E-201-C pH probe + module (analog output pin "Po").
// Wiring: V+ -> 5V, G -> GND, Po -> PH_R_TOP -> GPIO32, GPIO32 -> PH_R_BOTTOM -> GND
//         (resistor values are set in include/pins.h)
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
  Serial.printf("\n[test_ph] start, divider ratio %.3f\n", PH_DIVIDER_RATIO);
}

void loop() {
  float volts = readSensorVolts(PIN_PH, PH_DIVIDER_RATIO);
  float ph = 7.0f + (VOLTS_AT_PH7 - volts) / VOLTS_PER_PH;
  Serial.printf("ph: %.3f V  ->  pH %.2f (uncalibrated)\n", volts, ph);
  delay(1000);
}
