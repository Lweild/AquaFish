// Bench test: turbidity sensor (3-pin analog board: V, G, A).
// Wiring: V -> 5V, G -> GND, A -> 10k -> GPIO34, GPIO34 -> 20k -> GND
// Expect: clean water = highest voltage. Cloudy water = voltage drops.
#include <Arduino.h>
#include "pins.h"
#include "adc_util.h"

void setup() {
  Serial.begin(115200);
  Serial.println("\n[test_turbidity] start");
}

void loop() {
  float volts = readSensorVolts(PIN_TURBIDITY, DIVIDER_RATIO);
  Serial.printf("turbidity: %.3f V\n", volts);
  delay(1000);
}
