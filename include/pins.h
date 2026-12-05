// Pin map for both AquaFish boards (classic ESP32, ESP32-D0WD-V3, 4 MB flash, no PSRAM).
// Change a pin here and every test + the main firmware follows.
// Node and gateway are separate boards, so a GPIO number may appear in both sections.
#pragma once

// Analog sensors: ADC1 pins only (GPIO32-39 on classic ESP32). ADC2 stops working when WiFi is on.
// Divider: sensor OUT --10k-- GPIO --20k-- GND  =>  V_sensor = V_gpio * 1.5
constexpr float DIVIDER_RATIO = 1.5f;

// ---- Sensor node: temperature, pH, TDS ----
constexpr int PIN_DS18B20   = 4;   // needs 4.7k pull-up from data to 3.3 V
constexpr int PIN_PH        = 32;  // via its own divider below (module is 5 V)
constexpr int PIN_TDS       = 33;  // direct (board powered from 3.3 V, out <= 2.3 V)

// pH divider, as actually built: Po --R_TOP-- GPIO32 --R_BOTTOM-- GND (ohms).
// Change these two numbers if the resistors change; the ratio follows.
// Keep R_BOTTOM / (R_TOP + R_BOTTOM) <= 0.7 so the pin stays under 3.6 V.
constexpr float PH_R_TOP    = 1000.0f;  // 1k
constexpr float PH_R_BOTTOM = 2000.0f;  // 2k
constexpr float PH_DIVIDER_RATIO = (PH_R_TOP + PH_R_BOTTOM) / PH_R_BOTTOM;  // = 1.5

// ---- Gateway: turbidity, water level, stop button, servo ----
// Manual stop (E2 + safety rule): the dev board's own BOOT button, so no extra wiring.
// The board has a pull-up on GPIO0, so the pin reads LOW only while pressed.
// GPIO0 is a boot-mode pin: holding it during reset enters firmware-download mode instead.
constexpr int PIN_STOP_BUTTON = 0;
constexpr int PIN_TURBIDITY = 34;  // via 10k/20k divider (sensor is 5 V)
// Resistive water level strip (3-pin "Water Sensor": S, +, -).
// Guards the turbidity sensor: its top part (board side) must stay dry, so the strip
// is mounted to detect water rising to a danger line just below that top part.
// Powered from a GPIO, not 3.3 V, so it is only on while reading:
// constant current through wet traces corrodes them within weeks.
constexpr int PIN_WATER_LEVEL = 33;  // S, direct (sensor powered at 3.3 V, so S <= 3.3 V)
constexpr int PIN_WATER_POWER = 27;  // drives the sensor's "+" pin
// Feeder servo (brown = GND, red = 5 V / VIN, yellow = signal). GPIO18 is a plain
// output: not ADC, not a boot-mode pin, so the servo can't block startup.
constexpr int PIN_SERVO = 18;
