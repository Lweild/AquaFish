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
constexpr uint32_t SEND_CB_WAIT_MS = 100;  // how long to wait for the radio's delivery report
constexpr uint8_t  FAILS_BEFORE_RESCAN = 3;

// ---- Where to send ----
// Unicast to the gateway's STA MAC gives a radio-level ACK, so "delivered" is real.
// The gateway prints its MAC at boot; put it in secrets.h as
//   #define GATEWAY_MAC {0x24, 0x6F, 0x28, 0x12, 0x34, 0x56}
// Without it the node broadcasts: the gateway still receives, but delivery can't be confirmed.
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
bool     channelKnown = false;  // last scan saw the hotspot
uint32_t lastScanMs   = 0;
constexpr uint32_t BROADCAST_RESCAN_MS = 60000;  // broadcast can't detect a channel change: re-check

// Written by the WiFi task in onSent(), read by loop().
volatile bool sendDone = false;
volatile bool sendOk   = false;

// Runs in the WiFi driver's task: only set flags here.
void onSent(const esp_now_send_info_t* info, esp_now_send_status_t status) {
  sendOk   = (status == ESP_NOW_SEND_SUCCESS);
  sendDone = true;
}

// ESP-NOW only reaches the gateway on the channel of the hotspot the gateway joined.
// Hotspots pick (and may change) their channel, so look it up instead of hard-coding it.
// Returns true when the hotspot was seen. If it wasn't: in unicast mode step to the next
// channel and let the delivery reports decide; in broadcast mode there are no delivery
// reports, so a blind step means nothing: stay put and scan again on the next send.
bool findChannel() {
  int found = WiFi.scanNetworks(false, false, false, 120);
  int best = -1;
  for (int i = 0; i < found; i++) {
    if (WiFi.SSID(i) == WIFI_SSID) { best = WiFi.channel(i); break; }
  }
  WiFi.scanDelete();
  if (best > 0) {
    channel = best;
  } else if (UNICAST) {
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
  esp_now_register_send_cb(onSent);
  esp_now_peer_info_t peer{};
  memcpy(peer.peer_addr, PEER_MAC, 6);
  peer.channel = 0;            // 0 = whatever channel the radio is on now
  peer.ifidx   = WIFI_IF_STA;
  peer.encrypt = false;
  return esp_now_add_peer(&peer) == ESP_OK;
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
  channelKnown = findChannel();
  lastScanMs = millis();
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
  Serial.printf("ph: %.3f V -> %.2f | tds: %.3f V -> %.0f ppm (uncalibrated)\n",
                phVolts, p.ph, tdsVolts, p.tds_ppm);

  sendDone = false;
  esp_err_t err = esp_now_send(PEER_MAC, (const uint8_t*)&p, sizeof(p));
  if (err != ESP_OK) {
    Serial.printf("seq=%lu -> send error %s\n", (unsigned long)p.seq, esp_err_to_name(err));
    return;
  }
  uint32_t start = millis();
  while (!sendDone && millis() - start < SEND_CB_WAIT_MS) delay(1);

  bool delivered = sendDone && sendOk;
  if (!UNICAST) {
    // Broadcast frames are never ACKed, so "success" only means "transmitted" and can't
    // tell us the channel is wrong. Instead: rescan every send until the hotspot is seen,
    // then once a minute so a hotspot that restarts on a new channel is followed.
    Serial.printf("seq=%lu -> broadcast on ch %d\n", (unsigned long)p.seq, channel);
    if (!channelKnown || millis() - lastScanMs >= BROADCAST_RESCAN_MS) {
      channelKnown = findChannel();
      lastScanMs = millis();
    }
    return;
  }
  Serial.printf("seq=%lu -> %s (ch %d)\n", (unsigned long)p.seq,
                delivered ? "delivered" : "NOT delivered", channel);
  failsInRow = delivered ? 0 : failsInRow + 1;
  if (failsInRow >= FAILS_BEFORE_RESCAN) {
    // Gateway off, or the hotspot moved to another channel: look again.
    failsInRow = 0;
    findChannel();
  }
}
