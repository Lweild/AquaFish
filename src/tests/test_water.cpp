// Bench test: resistive water level strip (red "Water Sensor", pins S + -).
// Wiring: + -> GPIO27 (power, switched by code), - -> GND, S -> GPIO33 (no divider)
// Expect: dry = about 0 V. Dip the bottom of the strip in water = voltage rises,
//         deeper = higher. Never let water reach the components or the pins.
// Purpose: warn before the water rises to the turbidity sensor's top part, which must
// stay dry. Mount the strip so "reached" = water at that danger line.
#include <Arduino.h>
#include "water_level.h"  // read + "reached" decision, shared with the gateway

bool reached = false;

void setup() {
  Serial.begin(115200);
  waterLevelSetup();
  Serial.println("\n[test_water] start");
}

void loop() {
  float volts = readWaterVolts();
  bool now = updateWaterReached(volts, reached);
  if (now != reached) {
    Serial.printf("water: changed to %s\n", now ? "REACHED" : "BELOW");
  }
  reached = now;
  Serial.printf("water: %.3f V  ->  %s\n", volts, reached ? "reached" : "below");
  delay(1000);
}
