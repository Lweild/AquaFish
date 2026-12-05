// Bench test: E-201-C pH probe + module (analog output pin "Po").
// Wiring: V+ -> 5V, G -> GND, Po -> PH_R_TOP -> GPIO32, GPIO32 -> PH_R_BOTTOM -> GND
//         (resistor values are set in include/pins.h)
// Voltage goes UP in acid, DOWN in base. The conversion comes from
// include/calibration.h, so this test and the node firmware always agree.
// To recalibrate: put the probe in the reference water, wait until the volts stop
// drifting (a few minutes), then copy the volts into PH_CAL_VOLTS there.
#include <Arduino.h>
#include "pins.h"
#include "adc_util.h"
#include "calibration.h"

void setup() {
  Serial.begin(115200);
  Serial.printf("\n[test_ph] start, divider ratio %.3f, %.3f V at pH 7\n",
                PH_DIVIDER_RATIO, PH_VOLTS_AT_7);
}

void loop() {
  float volts = readSensorVolts(PIN_PH, PH_DIVIDER_RATIO);
  Serial.printf("ph: %.3f V  ->  pH %.2f\n", volts, phFromVolts(volts));
  delay(1000);
}
