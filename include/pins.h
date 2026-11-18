// Pin map for both AquaFish boards (classic ESP32, ESP32-D0WD-V3, 4 MB flash, no PSRAM).
// Change a pin here and every test + the main firmware follows.
// Node and gateway are separate boards, so a GPIO number may appear in both sections.
#pragma once

// Analog sensors: ADC1 pins only (GPIO32-39 on classic ESP32). ADC2 stops working when WiFi is on.
// Divider: sensor OUT --10k-- GPIO --20k-- GND  =>  V_sensor = V_gpio * 1.5
constexpr float DIVIDER_RATIO = 1.5f;

// ---- Sensor node: temperature, pH, TDS ----
constexpr int PIN_DS18B20   = 4;   // needs 4.7k pull-up from data to 3.3 V
constexpr int PIN_PH        = 32;  // via 10k/20k divider (module is 5 V)
constexpr int PIN_TDS       = 35;  // direct (board powered from 3.3 V, out <= 2.3 V)

// ---- Gateway: turbidity, load cell (+ water level, servo: pins TBD) ----
constexpr int PIN_TURBIDITY = 34;  // via 10k/20k divider (sensor is 5 V)
constexpr int PIN_HX711_DT  = 16;
constexpr int PIN_HX711_SCK = 17;
