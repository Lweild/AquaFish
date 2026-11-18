// AquaFish SENSOR NODE
// Reads water sensors (temp, pH, TDS) and sends SensorPacket to the gateway.
// No WiFi / cloud code here.
#include <Arduino.h>
#include "pins.h"
#include "message.h"

constexpr uint8_t NODE_ID = 1;
uint32_t seq = 0;
uint32_t bootId = 0;

void setup() {
  Serial.begin(115200);
  // TODO: init DS18B20, ADC pins
  // TODO: init link to gateway (UART or ESP-NOW)
  // Pick boot_id AFTER the radio is on: esp_random() is only truly random
  // while WiFi/Bluetooth is running (it uses RF noise as its entropy source).
  bootId = esp_random();
}

void loop() {
  SensorPacket p{};
  p.version = MSG_VERSION;
  p.node_id = NODE_ID;
  p.boot_id = bootId;
  p.seq     = seq++;
  // TODO: fill p.temp_c, p.ph, p.tds_ppm from sensors
  // TODO: send p to gateway
  delay(2000);
}
