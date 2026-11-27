// AquaFish GATEWAY
// Receives SensorPacket from nodes, reads its own sensors (turbidity, load cell, water level),
// controls the servo feeder, runs AI, uploads to Supabase, sends notifications.
//
// STEP 2 (current): node packets arrive over ESP-NOW, the gateway adds its own turbidity
// reading and inserts one row per packet into Supabase over HTTPS.
// Not yet: load cell, water level, servo, AI, store-and-forward, separate FreeRTOS tasks.
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_mac.h>
#include "pins.h"
#include "message.h"
#include "adc_util.h"
#include "certs.h"    // root CA for *.supabase.co (public, committed)
#include "secrets.h"  // WiFi + Supabase credentials (git-ignored, never printed)

// ---- Duplicate filter (E4) ----
// A node re-sends a packet when the gateway's ACK gets lost, so the same packet
// can arrive more than once. Remember the newest packet seen from each node.
// node_id is used directly as the index, so valid ids are 0 .. MAX_NODES-1.
// (Called for every packet. There is no application-level ACK yet, so nodes don't
//  retry; ESP-NOW's own radio ACK is all a node gets for now.)
constexpr uint8_t MAX_NODES = 8;

struct NodeState {
  bool     seen     = false;  // false until the first packet from this node
  uint32_t boot_id  = 0;      // boot_id of the newest packet accepted
  uint32_t last_seq = 0;      // seq of the newest packet accepted
};
NodeState nodes[MAX_NODES];

// Returns true if the packet is new and should be processed (and records it),
// false if it is a duplicate or comes from a node_id we cannot track.
// Once the E4 ACK exists, the caller will ACK the packet either way, so the node stops retrying.
bool acceptPacket(const SensorPacket& p) {
  // TODO(human)
  return true;
}

// ---- Timing (all bounded: nothing here may block forever) ----
constexpr uint32_t SEND_PERIOD_MS       = 5000;   // simulated nodes only; real nodes set their own pace
constexpr uint32_t WIFI_CONNECT_WAIT_MS = 15000;
constexpr uint32_t HTTP_TIMEOUT_MS      = 10000;
constexpr uint32_t TLS_HANDSHAKE_S      = 10;     // WiFiClientSecure takes seconds
constexpr uint32_t LOGIN_RETRY_MS       = 30000;  // don't hammer /auth: it is rate-limited
constexpr uint32_t TOKEN_EARLY_REFRESH_MS = 60000; // refresh 1 min before the JWT expires

// ---- Supabase session (kept in RAM only, never printed) ----
struct Session {
  String   accessToken;
  String   refreshToken;
  uint32_t expiresAtMs = 0;   // millis() when accessToken stops being valid
  bool valid() const { return accessToken.length() > 0; }
  void clear() { accessToken = ""; refreshToken = ""; expiresAtMs = 0; }
};
Session session;
uint32_t nextLoginAttemptMs = 0;

WiFiClientSecure tls;
uint32_t bootId = 0;   // this gateway's boot counter (rows carry the NODE's boot_id)

// ---------------------------------------------------------------- WiFi
// Returns true when connected. If not, tries once to (re)connect, waiting at most
// WIFI_CONNECT_WAIT_MS, so a missing hotspot only delays the loop, never hangs it.
bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  Serial.printf("wifi: connecting to \"%s\"...", WIFI_SSID);
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_CONNECT_WAIT_MS) {
    delay(250);
  }
  if (WiFi.status() == WL_CONNECTED) {
    // The channel matters: ESP-NOW nodes must be on the hotspot's channel to reach us.
    Serial.printf(" OK, IP %s, %d dBm, channel %d\n", WiFi.localIP().toString().c_str(),
                  (int)WiFi.RSSI(), (int)WiFi.channel());
    return true;
  }
  Serial.printf(" failed (status %d), will retry\n", (int)WiFi.status());
  return false;
}

// ---------------------------------------------------------------- HTTPS
// POSTs a JSON body to SUPABASE_URL + path. Returns the HTTP status, or a negative
// HTTPClient error (connection / TLS / timeout). The response body goes to *response.
// One HTTPClient for the whole program: a local one closes the TLS socket in its
// destructor, which forced a full TLS handshake (1-2 s) for every row.
HTTPClient http;

int supabasePost(const char* path, const String& body, bool withUserToken,
                 const char* prefer, String* response) {
  http.setReuse(true);  // keep-alive: later requests reuse the open TLS connection
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(tls, String(SUPABASE_URL) + path)) return HTTPC_ERROR_CONNECTION_REFUSED;

  http.addHeader("Content-Type", "application/json");
  http.addHeader("apikey", SUPABASE_KEY);  // identifies the project (publishable key)
  if (withUserToken) {
    // Identifies the gateway USER: this is what RLS checks for INSERT.
    http.addHeader("Authorization", "Bearer " + session.accessToken);
  }
  if (prefer) http.addHeader("Prefer", prefer);

  int code = http.POST(body);
  if (response) *response = (code > 0) ? http.getString() : String();
  http.end();
  // A kept-alive socket can be dead (WiFi drop, server idle timeout): close it after any
  // connection-level error so the next request starts a fresh handshake.
  if (code < 0) tls.stop();
  return code;
}

// Short, secret-free description of a failed request for the log line.
String describeError(int code, const String& body) {
  if (code < 0) return HTTPClient::errorToString(code);
  JsonDocument err;
  if (deserializeJson(err, body) == DeserializationError::Ok) {
    // GoTrue uses error_description / msg, PostgREST uses message.
    for (const char* key : {"message", "error_description", "msg", "error"}) {
      if (err[key].is<const char*>()) return "HTTP " + String(code) + " " + err[key].as<String>();
    }
  }
  return "HTTP " + String(code);
}

// ---------------------------------------------------------------- Auth (GoTrue)
// Shared by password login and refresh: both return the same token JSON.
bool requestToken(const char* grantType, const String& body) {
  String path = String("/auth/v1/token?grant_type=") + grantType;
  String resp;
  int code = supabasePost(path.c_str(), body, false, nullptr, &resp);
  if (code != 200) {
    Serial.printf("auth: %s failed: %s\n", grantType, describeError(code, resp).c_str());
    return false;
  }

  // The response also holds the whole user object; keep only what we need.
  JsonDocument filter;
  filter["access_token"]  = true;
  filter["refresh_token"] = true;
  filter["expires_in"]    = true;
  JsonDocument doc;
  if (deserializeJson(doc, resp, DeserializationOption::Filter(filter)) != DeserializationError::Ok ||
      !doc["access_token"].is<const char*>()) {
    Serial.printf("auth: %s: unexpected response\n", grantType);
    return false;
  }
  session.accessToken  = doc["access_token"].as<String>();
  session.refreshToken = doc["refresh_token"].as<String>();
  uint32_t expiresIn   = doc["expires_in"] | 3600;
  session.expiresAtMs  = millis() + expiresIn * 1000UL;
  Serial.printf("auth: %s OK, token valid %lu s\n", grantType, (unsigned long)expiresIn);
  return true;
}

bool login() {
  JsonDocument doc;
  doc["email"]    = GATEWAY_EMAIL;
  doc["password"] = GATEWAY_PASSWORD;
  String body;
  serializeJson(doc, body);
  return requestToken("password", body);
}

bool refreshSession() {
  if (session.refreshToken.isEmpty()) return false;
  JsonDocument doc;
  doc["refresh_token"] = session.refreshToken;
  String body;
  serializeJson(doc, body);
  return requestToken("refresh_token", body);
}

// Refresh first (cheap, no password on the wire); fall back to a full login.
bool renewSession() {
  if (refreshSession()) return true;
  session.clear();
  return login();
}

// Makes sure we hold a usable token. Login failures back off for LOGIN_RETRY_MS.
bool ensureSession() {
  if (session.valid() && (int32_t)(session.expiresAtMs - millis()) > (int32_t)TOKEN_EARLY_REFRESH_MS) {
    return true;
  }
  if ((int32_t)(millis() - nextLoginAttemptMs) < 0) return false;  // still backing off
  bool ok = session.valid() ? renewSession() : login();
  if (!ok) nextLoginAttemptMs = millis() + LOGIN_RETRY_MS;
  return ok;
}

// ---------------------------------------------------------------- Node link (ESP-NOW)
// The receive callback runs inside the WiFi driver's task. An HTTPS upload there would
// stall the radio for seconds, so it only validates the size and copies the packet into
// a FreeRTOS queue; loop() does the slow work. (Same pattern E1/E2 will use later.)
struct RxItem {
  SensorPacket packet;
  uint8_t      mac[6];
  int8_t       rssi;
  uint32_t     rxMs;    // millis() when it arrived: rows get received_at = upload time
};
// Older than this when loop() gets to it (e.g. after a WiFi outage) = drop it. The row
// would be stamped "now" and pass the dashboard's 60 s freshness check with old values.
constexpr uint32_t MAX_PACKET_AGE_MS = 30000;
constexpr UBaseType_t RX_QUEUE_LEN = 16;
QueueHandle_t rxQueue = nullptr;
volatile uint32_t rxBadSize = 0;   // wrong length or version: another device, or old firmware
volatile uint32_t rxQueueFull = 0; // loop() fell behind (e.g. a long WiFi reconnect)

void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(SensorPacket) || data[0] != MSG_VERSION) { rxBadSize++; return; }
  RxItem item;
  memcpy(&item.packet, data, sizeof(SensorPacket));
  memcpy(item.mac, info->src_addr, 6);
  item.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  item.rxMs = millis();
  if (xQueueSend(rxQueue, &item, 0) != pdTRUE) rxQueueFull++;  // never block the WiFi task
}

bool startEspNow() {
  rxQueue = xQueueCreate(RX_QUEUE_LEN, sizeof(RxItem));
  if (!rxQueue || esp_now_init() != ESP_OK) return false;
  return esp_now_register_recv_cb(onReceive) == ESP_OK;
}

// ---------------------------------------------------------------- Gateway's own sensors
// Turbidity is read here, not on the node (see CLAUDE.md). Set false if it isn't wired:
// a floating ADC pin would upload noise that looks like a real trend.
// Later, when the servo exists: skip this read while it moves (its current shifts the ADC).
constexpr bool READ_TURBIDITY = true;

float readTurbidityVolts() {
  if (!READ_TURBIDITY) return NAN;
  return readSensorVolts(PIN_TURBIDITY, DIVIDER_RATIO, 20);
}

// ---------------------------------------------------------------- Simulated nodes
// Scalability demo: extra nodes generated on the gateway itself, pushed through the SAME
// queue as real packets, so every row still goes through acceptPacket() and the upload path.
// 0 = off. With 2, rows for node2 and node3 appear next to the real node1.
constexpr uint8_t SIMULATED_NODES = 0;

float wobble(float centre, float spread) {
  return centre + spread * ((float)random(-1000, 1001) / 1000.0f);
}

void injectSimulatedPackets() {
  static uint32_t lastMs = 0, simSeq = 0;
  if (SIMULATED_NODES == 0 || (lastMs != 0 && millis() - lastMs < SEND_PERIOD_MS)) return;
  lastMs = millis();
  for (uint8_t i = 0; i < SIMULATED_NODES; i++) {
    RxItem item{};
    item.packet.version = MSG_VERSION;
    item.packet.node_id = 2 + i;
    item.packet.boot_id = bootId;       // the gateway's own boot counter
    item.packet.seq     = simSeq;
    item.packet.temp_c  = wobble(26.0f, 0.5f);
    item.packet.ph      = wobble(7.0f, 0.2f);
    item.packet.tds_ppm = wobble(180.0f, 10.0f);
    item.rxMs           = millis();
    xQueueSend(rxQueue, &item, 0);
  }
  simSeq++;
}

// ---------------------------------------------------------------- Upload
// NAN means "no value" (e.g. temperature probe unplugged). JSON has no NaN, and the
// column should say "missing", not a fake 0, so it becomes NULL.
void putReal(JsonDocument& doc, const char* key, float value, float scale) {
  if (isnan(value) || isinf(value)) doc[key] = nullptr;
  else doc[key] = roundf(value * scale) / scale;
}

String buildRow(const SensorPacket& p, float turbidityVolts) {
  JsonDocument doc;
  doc["node_id"] = String("node") + p.node_id;
  doc["boot_id"] = p.boot_id;
  doc["seq"]     = p.seq;
  putReal(doc, "temp_c",      p.temp_c,  100);
  putReal(doc, "ph",          p.ph,      100);
  putReal(doc, "tds_ppm",     p.tds_ppm, 1);
  putReal(doc, "turbidity_v", turbidityVolts, 1000);
  // food_g and water_ok stay NULL until the load cell and water level sensor are wired in.
  // measured_at uses the database default now(): fine while every row is sent at once.
  // Store-and-forward (E4) will have to send the real measurement time instead.
  String body;
  serializeJson(doc, body);
  return body;
}

// Inserts one row. Returns the HTTP status or a negative error; *errText explains failures.
int insertRow(const String& body, String* errText) {
  if (!ensureWifi())    { *errText = "skipped: no WiFi";       return -1000; }
  if (!ensureSession()) { *errText = "skipped: not logged in"; return -1001; }

  String resp;
  // return=minimal: no row echoed back, a plain 201 is all we need.
  int code = supabasePost("/rest/v1/readings", body, true, "return=minimal", &resp);
  if (code == 401) {
    // Token expired or revoked: renew once and retry the same row.
    Serial.println("  HTTP 401, renewing session");
    if (renewSession()) {
      code = supabasePost("/rest/v1/readings", body, true, "return=minimal", &resp);
    } else {
      nextLoginAttemptMs = millis() + LOGIN_RETRY_MS;
    }
  }
  if (code != 201) *errText = describeError(code, resp);
  return code;
}

// One packet in, one row out. A failed upload is dropped (and logged): there is no
// microSD buffer yet, so a gap in seq in the table means a lost reading.
void handlePacket(const RxItem& item) {
  const SensorPacket& p = item.packet;
  char who[48];
  snprintf(who, sizeof(who), "rx node%u boot=%lu seq=%lu (%d dBm)", p.node_id,
           (unsigned long)p.boot_id, (unsigned long)p.seq, item.rssi);

  uint32_t ageMs = millis() - item.rxMs;
  if (ageMs > MAX_PACKET_AGE_MS) {
    Serial.printf("%s -> stale (%lu s old), dropped\n", who, (unsigned long)(ageMs / 1000));
    return;
  }
  if (!acceptPacket(p)) {
    Serial.printf("%s -> duplicate, dropped\n", who);
    return;
  }
  String body = buildRow(p, readTurbidityVolts());
  String err;
  int code = insertRow(body, &err);
  if (code == 201) Serial.printf("%s -> HTTP 201\n", who);
  else             Serial.printf("%s -> %s\n", who, err.c_str());
}

// boot_id = how many times this gateway has booted, kept in NVS flash.
// Used by simulated nodes. Stays below 2^31: readings.boot_id is a signed Postgres integer.
uint32_t nextBootId() {
  Preferences prefs;
  prefs.begin("aquafish", false);
  uint32_t id = (prefs.getUInt("boot_id", 0) + 1) & 0x7FFFFFFF;
  prefs.putUInt("boot_id", id);
  prefs.end();
  return id;
}

void setup() {
  Serial.begin(115200);
  delay(300);
  bootId = nextBootId();

  // TODO: init HX711, water level, servo

  // E5: verify the server against the real root CA. No setInsecure() anywhere.
  tls.setCACert(SUPABASE_ROOT_CA);
  tls.setHandshakeTimeout(TLS_HANDSHAKE_S);

  WiFi.mode(WIFI_STA);
  // Modem sleep makes the radio doze between AP beacons and miss ESP-NOW frames.
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  Serial.printf("\n[gateway] step 2: ESP-NOW nodes -> Supabase, boot_id=%lu\n", (unsigned long)bootId);
  // Nodes need this MAC (secrets.h GATEWAY_MAC) to unicast with a delivery ACK.
  // Read from eFuse: WiFi.macAddress() returns zeros until the driver has fully started.
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  Serial.printf("[gateway] MAC %02x:%02x:%02x:%02x:%02x:%02x  (secrets.h: #define GATEWAY_MAC "
                "{0x%02x, 0x%02x, 0x%02x, 0x%02x, 0x%02x, 0x%02x})\n",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  if (!startEspNow()) Serial.println("link: ESP-NOW init failed");
  ensureWifi();
}

// Keep WiFi up even when no packets arrive. Without this there is a deadlock: while the
// gateway is offline its radio sits on an arbitrary channel, the node follows the
// HOTSPOT's channel, no packet ever arrives, and nothing ever retries the connection.
constexpr uint32_t WIFI_RETRY_MS = 20000;

void keepWifiUp() {
  static uint32_t lastTryMs = 0;
  if (WiFi.status() == WL_CONNECTED || millis() - lastTryMs < WIFI_RETRY_MS) return;
  ensureWifi();
  lastTryMs = millis();
}

void loop() {
  keepWifiUp();
  injectSimulatedPackets();

  RxItem item;
  // Wait up to 100 ms for a packet: sleeps instead of spinning, still checks the rest often.
  if (xQueueReceive(rxQueue, &item, pdMS_TO_TICKS(100)) == pdTRUE) {
    handlePacket(item);
  }

  static uint32_t reportedBad = 0, reportedFull = 0;
  if (rxBadSize != reportedBad || rxQueueFull != reportedFull) {
    reportedBad = rxBadSize; reportedFull = rxQueueFull;
    Serial.printf("link: %lu bad packets, %lu dropped (queue full) so far\n",
                  (unsigned long)reportedBad, (unsigned long)reportedFull);
  }
}
