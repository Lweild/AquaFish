// Resistive water level strip, shared by test_water and the gateway's sensing task,
// so the bench test and the real firmware decide "reached" in exactly the same way.
// Purpose: warn before the water rises to the turbidity sensor's top part, which must
// stay dry. Mount the strip so "reached" = water at that danger line.
#pragma once
#include <Arduino.h>
#include "pins.h"
#include "adc_util.h"

constexpr uint32_t WATER_SETTLE_MS = 10;  // let the output rise after powering on

// Hysteresis: two thresholds, so ripples around the line can't flip the state every second.
// REACHED_VOLTS: measured with test_water, water at the danger line = 1.3 V.
// CLEAR_VOLTS: lower, so "reached" sticks until the water has really dropped. PLACEHOLDER
// (see docs/WIRING.md checklist): note the voltage a bit below the line and put it here.
constexpr float REACHED_VOLTS = 1.3f;
constexpr float CLEAR_VOLTS   = 1.15f;

// Call once before the first read: the strip's "+" is driven by a GPIO.
inline void waterLevelSetup() {
  pinMode(PIN_WATER_POWER, OUTPUT);
  digitalWrite(PIN_WATER_POWER, LOW);
}

// Power the strip only for the moment of the reading (see pins.h): constant current
// through wet traces corrodes them. delay() is vTaskDelay() on the ESP32, so other
// tasks run while this waits.
inline float readWaterVolts() {
  digitalWrite(PIN_WATER_POWER, HIGH);
  delay(WATER_SETTLE_MS);
  float volts = readSensorVolts(PIN_WATER_LEVEL, 1.0f, 20);
  digitalWrite(PIN_WATER_POWER, LOW);
  return volts;
}

// Decide whether water has reached the line, given the new reading and the
// previous decision. Called once per second.
// Leaving "reached" is the harder direction on purpose: a false "reached" only skips a
// meal, a false "below" could let the turbidity sensor's top part get wet.
inline bool updateWaterReached(float volts, bool wasReached) {
  if (wasReached) return volts > CLEAR_VOLTS;  // stay reached until clearly below the line
  return volts >= REACHED_VOLTS;
}
