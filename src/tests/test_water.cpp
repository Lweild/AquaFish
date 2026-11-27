// Bench test: resistive water level strip (red "Water Sensor", pins S + -).
// Wiring: + -> GPIO27 (power, switched by code), - -> GND, S -> GPIO33 (no divider)
// Expect: dry = about 0 V. Dip the bottom of the strip in water = voltage rises,
//         deeper = higher. Never let water reach the components or the pins.
#include <Arduino.h>
#include "pins.h"
#include "adc_util.h"

constexpr uint32_t SETTLE_MS = 10;  // let the output rise after powering on

// Volts at which the strip counts as "water reached". Find it with the test:
// note the voltage when the water is at the line you care about.
constexpr float REACHED_VOLTS = 1.0f;

// Power the strip only for the moment of the reading (see pins.h).
float readWaterVolts() {
  digitalWrite(PIN_WATER_POWER, HIGH);
  delay(SETTLE_MS);
  float volts = readSensorVolts(PIN_WATER_LEVEL, 1.0f, 20);
  digitalWrite(PIN_WATER_POWER, LOW);
  return volts;
}

// Decide whether water has reached the line, given the new reading and the
// previous decision. Called once per second.
bool updateWaterReached(float volts, bool wasReached) {
  // TODO(human): decide when the state flips.
  return volts >= REACHED_VOLTS;
}

bool reached = false;

void setup() {
  Serial.begin(115200);
  pinMode(PIN_WATER_POWER, OUTPUT);
  digitalWrite(PIN_WATER_POWER, LOW);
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
