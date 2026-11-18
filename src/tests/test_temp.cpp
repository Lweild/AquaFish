// Bench test: DS18B20 waterproof temperature probe.
// Wiring: red -> 3.3V, black -> GND, yellow (data) -> GPIO4,
//         plus a 4.7k resistor between data and 3.3V.
// Expect: room temperature. Hold the probe in your hand = value rises.
// "-127.00" means the probe was not found: check the pull-up and wiring.
#include <Arduino.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include "pins.h"

OneWire oneWire(PIN_DS18B20);
DallasTemperature probes(&oneWire);

// Explains WHY the probe is missing by looking at the raw data line.
void diagnoseBus() {
  // 1) With nothing driving the line, the 4.7k pull-up should hold it HIGH.
  pinMode(PIN_DS18B20, INPUT);
  delay(5);
  bool idleHigh = digitalRead(PIN_DS18B20);

  // 2) Does the line follow the ESP32's weak internal pull-down / pull-up?
  //    If yes, nothing external is holding it: the 4.7k resistor is missing.
  pinMode(PIN_DS18B20, INPUT_PULLDOWN);
  delay(5);
  bool lowWithPulldown = !digitalRead(PIN_DS18B20);
  pinMode(PIN_DS18B20, INPUT_PULLUP);
  delay(5);
  bool highWithPullup = digitalRead(PIN_DS18B20);
  pinMode(PIN_DS18B20, INPUT);

  // 3) A reset pulse: any live 1-Wire device answers with a "presence" pulse.
  bool presence = oneWire.reset();

  Serial.printf("diag: idle=%s presence=%s -> ",
                idleHigh ? "HIGH" : "LOW", presence ? "yes" : "no");
  if (!highWithPullup) {
    Serial.println("data line is stuck LOW: data is shorted to GND, or red/black are swapped.");
  } else if (lowWithPulldown) {
    Serial.println("line is floating: the 4.7k pull-up (data to 3.3V) is missing or not connected.");
  } else if (!presence) {
    Serial.printf("pull-up OK but no probe answers: yellow wire not on GPIO%d, "
                  "or probe has no power/GND.\n", PIN_DS18B20);
  } else {
    Serial.println("a device answers but can't be read: loose contact or long/noisy wire.");
  }
}

void setup() {
  Serial.begin(115200);
  probes.begin();
  Serial.printf("\n[test_temp] start, probes found: %d\n", probes.getDeviceCount());
}

void loop() {
  probes.requestTemperatures();
  float celsius = probes.getTempCByIndex(0);
  if (celsius == DEVICE_DISCONNECTED_C) {
    Serial.println("temp: probe not found");
    diagnoseBus();
    probes.begin();  // re-scan so a fixed wire is picked up without a reset
  } else {
    Serial.printf("temp: %.2f C\n", celsius);
  }
  delay(1000);
}
