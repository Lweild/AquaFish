// AquaFish SENSOR NODE
// Reads water sensors (temp, pH, TDS) and sends SensorPacket to the gateway over ESP-NOW.
// The node never joins WiFi and never talks to the cloud: the radio is only used for ESP-NOW.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_mac.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include "pins.h"
#include "message.h"
#include "adc_util.h"
#include "calibration.h"
#include "secrets.h"  // WIFI_SSID (only to find the gateway's channel) and GATEWAY_MAC

constexpr uint8_t  NODE_ID        = 1;
constexpr uint32_t SEND_PERIOD_MS = 5000;
// E4: the gateway answers every packet it has queued with an AckPacket. No ACK in
// ACK_WAIT_MS -> send the SAME packet (same seq) again, up to SEND_TRIES times in all.
// The gateway drops the repeats it already has, so a lost ACK never makes a second row.
constexpr uint32_t ACK_WAIT_MS = 250;
constexpr uint8_t  SEND_TRIES  = 3;
constexpr uint8_t  FAILS_BEFORE_RESCAN = 3;  // packets lost in a row (after all tries) -> rescan

// ---- Where to send ----
// Unicast to the gateway's STA MAC: only the gateway's radio takes the frame.
// The gateway prints its MAC at boot; put it in secrets.h as
//   #define GATEWAY_MAC {0x24, 0x6F, 0x28, 0x12, 0x34, 0x56}
// Without it the node broadcasts. Delivery is confirmed either way, by the gateway's
// AckPacket (sent back to this node's MAC), not by the radio.
#ifdef GATEWAY_MAC
const uint8_t PEER_MAC[6] = GATEWAY_MAC;
constexpr bool UNICAST = true;
#else
const uint8_t PEER_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr bool UNICAST = false;
#endif

OneWire oneWire(PIN_DS18B20);
DallasTemperature probes(&oneWire);

uint32_t seq    = 0;
uint32_t bootId = 0;
uint8_t  channel = 1;
uint8_t  failsInRow = 0;

// The packet loop() is waiting on (set before sending) and whether its ACK came.
// Written by onReceive() in the WiFi driver's task, read by loop().
volatile uint32_t waitBoot = 0;
volatile uint32_t waitSeq  = 0;
volatile bool     acked    = false;

// Runs in the WiFi driver's task: only compare and set a flag here.
// An ACK for another node, an older boot or another seq is ignored.
void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(AckPacket) || data[0] != MSG_VERSION) return;
  AckPacket a;
  memcpy(&a, data, sizeof(a));
  if (a.node_id == NODE_ID && a.boot_id == waitBoot && a.seq == waitSeq) acked = true;
}

// ESP-NOW only reaches the gateway on the channel of the hotspot the gateway joined.
// Hotspots pick (and may change) their channel, so look it up instead of hard-coding it.
// Returns true when the hotspot was seen. If it wasn't, step to the next channel and let
// the gateway's ACKs decide whether it was the right one.
bool findChannel() {
  int found = WiFi.scanNetworks(false, false, false, 120);
  int best = -1;
  for (int i = 0; i < found; i++) {
    if (WiFi.SSID(i) == WIFI_SSID) { best = WiFi.channel(i); break; }
  }
  WiFi.scanDelete();
  if (best > 0) {
    channel = best;
  } else {
    channel = channel % 13 + 1;
  }
  esp_err_t err = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  uint8_t actual; wifi_second_chan_t second;
  esp_wifi_get_channel(&actual, &second);  // report what the radio is really on
  Serial.printf("link: \"%s\" %s, radio on channel %u%s\n", WIFI_SSID,
                best > 0 ? "found" : "not seen", actual,
                err == ESP_OK ? "" : " (set_channel failed)");
  return best > 0;
}

bool startEspNow() {
  if (esp_now_init() != ESP_OK) return false;
  esp_now_register_recv_cb(onReceive);
  esp_now_peer_info_t peer{};
  memcpy(peer.peer_addr, PEER_MAC, 6);
  peer.channel = 0;            // 0 = whatever channel the radio is on now
  peer.ifidx   = WIFI_IF_STA;
  peer.encrypt = false;
  return esp_now_add_peer(&peer) == ESP_OK;
}

// Sends p and waits for the gateway's ACK; re-sends the same packet if none comes.
// Returns true once ACKed. Blocks at most SEND_TRIES * ACK_WAIT_MS (750 ms).
bool sendWithRetry(const SensorPacket& p) {
  waitBoot = p.boot_id;
  waitSeq  = p.seq;
  for (uint8_t attempt = 1; attempt <= SEND_TRIES; attempt++) {
    acked = false;
    esp_err_t err = esp_now_send(PEER_MAC, (const uint8_t*)&p, sizeof(p));
    if (err == ESP_OK) {
      uint32_t start = millis();
      while (!acked && millis() - start < ACK_WAIT_MS) delay(1);
      if (acked) {
        Serial.printf("seq=%lu -> ACKed (try %u, ch %d)\n", (unsigned long)p.seq, attempt, channel);
        return true;
      }
      Serial.printf("seq=%lu -> no ACK (try %u/%u)\n", (unsigned long)p.seq, attempt, SEND_TRIES);
    } else {
      Serial.printf("seq=%lu -> send error %s (try %u/%u)\n", (unsigned long)p.seq,
                    esp_err_to_name(err), attempt, SEND_TRIES);
    }
  }
  return false;
}

// NAN = "no value": the gateway uploads it as NULL, the dashboard shows "—".
float readTempC() {
  probes.requestTemperatures();  // blocks ~750 ms at 12-bit resolution
  float c = probes.getTempCByIndex(0);
  if (c == DEVICE_DISCONNECTED_C) {
    Serial.println("temp: probe not found");
    probes.begin();  // re-scan so a fixed wire is picked up without a reset
    return NAN;
  }
  Serial.printf("temp: %.2f C\n", c);  // the dashboard's Web Serial reader parses this line
  return c;
}

void setup() {
  Serial.begin(115200);
  delay(300);
  probes.begin();

  WiFi.mode(WIFI_STA);   // radio on (needed for ESP-NOW), but never connects to an AP
  WiFi.disconnect();
  // The node never joins an AP, so it never learns the country and would stay on the
  // default "01" range (channels 1-11). Thailand allows 1-13; a hotspot may sit on 12/13.
  if (esp_wifi_set_country_code("TH", false) != ESP_OK) Serial.println("link: set country failed");
  // boot_id AFTER the radio is on: esp_random() is only truly random while RF is running.
  // Top bit cleared so it fits Postgres' signed integer column (see message.h).
  bootId = esp_random() & 0x7FFFFFFF;

  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);  // eFuse: WiFi.macAddress() can still be zeros here
  Serial.printf("\n[node %u] boot_id=%lu, MAC %02x:%02x:%02x:%02x:%02x:%02x, sending to %s\n",
                NODE_ID, (unsigned long)bootId, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                UNICAST ? "gateway (unicast)" : "broadcast (GATEWAY_MAC not set)");
  findChannel();
  if (!startEspNow()) Serial.println("link: ESP-NOW init failed");
}

void loop() {
  static uint32_t lastSendMs = 0;
  if (lastSendMs != 0 && millis() - lastSendMs < SEND_PERIOD_MS) { delay(10); return; }
  lastSendMs = millis();

  SensorPacket p{};
  p.version = MSG_VERSION;
  p.node_id = NODE_ID;
  p.boot_id = bootId;
  p.seq     = seq++;
  p.temp_c  = readTempC();
  float phVolts  = readSensorVolts(PIN_PH, PH_DIVIDER_RATIO);
  float tdsVolts = readSensorVolts(PIN_TDS);
  p.ph      = phFromVolts(phVolts);
  p.tds_ppm = tdsFromVolts(tdsVolts, p.temp_c);
  Serial.printf("ph: %.3f V -> %.2f | tds: %.3f V -> %.0f ppm (tds uncalibrated)\n",
                phVolts, p.ph, tdsVolts, p.tds_ppm);

  bool delivered = sendWithRetry(p);
  if (!delivered) {
    // The node keeps no buffer: this reading is lost (the gateway side buffers cloud outages).
    Serial.printf("seq=%lu -> LOST after %u tries\n", (unsigned long)p.seq, SEND_TRIES);
  }
  failsInRow = delivered ? 0 : failsInRow + 1;
  if (failsInRow >= FAILS_BEFORE_RESCAN) {
    // Gateway off, or the hotspot moved to another channel: look again.
    failsInRow = 0;
    findChannel();
  }
}
