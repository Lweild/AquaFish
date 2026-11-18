// Small ADC helper shared by the analog sensor tests.
#pragma once
#include <Arduino.h>

// Average `samples` readings and return the voltage at the SENSOR output
// (undoing the voltage divider). Use ratio = 1.0 when there is no divider.
inline float readSensorVolts(int pin, float ratio = 1.0f, int samples = 50) {
  uint32_t sumMilliVolts = 0;
  for (int i = 0; i < samples; i++) {
    sumMilliVolts += analogReadMilliVolts(pin);
    delay(2);
  }
  return (sumMilliVolts / (float)samples) / 1000.0f * ratio;
}
