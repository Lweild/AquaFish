// Bench test: 1 kg load cell + HX711.
// Load cell -> HX711: red -> E+, black -> E-, white -> A-, green -> A+
// HX711 -> ESP32:     VCC -> 3.3V, GND -> GND, DT -> GPIO16, SCK -> GPIO17
// Keep the load cell EMPTY while it starts (it zeroes itself).
// Expect: about 0 g when empty, changes when you press or add weight.
#include <Arduino.h>
#include <HX711.h>
#include "pins.h"

// Raw counts per gram.
// Default is the THEORETICAL value for a typical 1 kg cell, so no weights are
// needed to get approximate grams:
//   rated output 1.0 mV/V  x  HX711 gain 128  x  2^24 counts  /  1000 g  = 2147
// Cheap cells vary unit to unit, so expect roughly +-15 % error.
// For an exact value later: put a known weight on, then
//   CALIBRATION_FACTOR = (raw reading) / (weight in grams).
constexpr float CALIBRATION_FACTOR = 2147.0f;

HX711 scale;
bool zeroed = false;

void setup() {
  Serial.begin(115200);
  scale.begin(PIN_HX711_DT, PIN_HX711_SCK);
  // The HX711 says "ready" by pulling DT LOW. With nothing connected the pin
  // floats and can look ready by accident. The pull-up holds it HIGH instead,
  // so a missing HX711 is reported rather than read as garbage.
  pinMode(PIN_HX711_DT, INPUT_PULLUP);
  scale.set_scale(CALIBRATION_FACTOR);
  Serial.println("\n[test_loadcell] start, keep it empty");
}

// True only if a real HX711 is answering. A dead data line reads as 24 bits of
// all 0s (= 0) or all 1s (= -1); a working chip never returns exactly those.
bool hx711Alive() {
  if (!scale.wait_ready_timeout(1000)) return false;
  long raw = scale.read();
  return raw != 0 && raw != -1;
}

void loop() {
  if (hx711Alive()) {
    if (!zeroed) {
      // Zero only once the HX711 answers; tare() would hang forever otherwise.
      scale.tare(20);
      zeroed = true;
      Serial.println("loadcell: zeroed");
    }
    float grams = scale.get_units(10);
    Serial.printf("loadcell: %.1f g (approx, raw %.0f)\n", grams, grams * CALIBRATION_FACTOR);
  } else {
    Serial.println("loadcell: HX711 not found, check VCC, GND, DT and SCK");
  }
  delay(200);
}
