// Network task: the ONLY code that touches WiFi, the TLS socket and the Supabase session.
// It takes Readings from uploadQueue and inserts one row each into public.readings.
// Rows it can't deliver go to the flash outbox (buffer.cpp) and are re-sent later (E4).
// On control's REQ_AI_FETCH it also reads the newest laptop ai_results row for a meal check
// (backup AI), uploads the on-board AI's verdicts to ai_results, and sends queued
// caretaker alerts to public.alerts (Discord).
// Everything here may block for seconds (WiFi reconnect, TLS handshake, HTTP timeout).
// That is fine because this task waits alone: sensing, ingest and control keep running.
#include "gateway.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <new>
#include "certs.h"    // root CA for *.supabase.co (public, committed)
#include "secrets.h"  // WiFi + Supabase credentials (git-ignored, never printed)

// ---- Timing (all bounded: nothing here may block forever) ----
constexpr uint32_t WIFI_CONNECT_WAIT_MS   = 15000;
constexpr uint32_t WIFI_RETRY_MS          = 20000;
constexpr uint32_t HTTP_TIMEOUT_MS        = 10000;
constexpr uint32_t TLS_HANDSHAKE_S        = 10;     // WiFiClientSecure takes seconds
constexpr uint32_t LOGIN_RETRY_MS         = 30000;  // don't hammer /auth: it is rate-limited
constexpr uint32_t TOKEN_EARLY_REFRESH_MS = 60000;  // refresh 1 min before the JWT expires
// After a failed insert, stop trying live rows for this long: they go straight to the
// outbox instead of each one waiting out a 10 s timeout while uploadQueue fills up.
constexpr uint32_t CLOUD_RETRY_MS         = 15000;
// Rows normally carry their real measured_at (NTP). Only before the first sync is there
// no clock: then the database's now() is used, which is right only for a fresh row.
// Older than this with no clock = dropped, or it would show old values as live.
constexpr uint32_t MAX_UNTIMED_AGE_MS     = 30000;

// ---- Supabase session (kept in RAM only, never printed) ----
struct Session {
  String   accessToken;
  String   refreshToken;
  uint32_t expiresAtMs = 0;   // millis() when accessToken stops being valid
  bool valid() const { return accessToken.length() > 0; }
  void clear() { accessToken = ""; refreshToken = ""; expiresAtMs = 0; }
};
static Session  session;
static uint32_t nextLoginAttemptMs = 0;

static WiFiClientSecure tls;
// One HTTPClient for the whole program: a local one closes the TLS socket in its
// destructor, which forced a full TLS handshake (1-2 s) for every row.
static HTTPClient http;

void networkSetup() {
  // E5: verify the server against the real root CA. No setInsecure() anywhere.
  tls.setCACert(SUPABASE_ROOT_CA);
  tls.setHandshakeTimeout(TLS_HANDSHAKE_S);
  outboxSetup();
}

// NTP: the ESP32's SNTP client syncs in the background once WiFi is up, then re-syncs
// by itself about every hour. UTC (offset 0): rows send "...Z" timestamps.
static void startClock() {
  static bool started = false;
  if (started) return;
  started = true;
  configTime(0, 0, "pool.ntp.org", "time.google.com");
}

// ---------------------------------------------------------------- WiFi
// Returns true when connected. If not, tries once to (re)connect, waiting at most
// WIFI_CONNECT_WAIT_MS. Only this task waits; the rest of the gateway keeps going.
static bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  Serial.printf("wifi: connecting to \"%s\"\n", WIFI_SSID);
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_CONNECT_WAIT_MS) {
    vTaskDelay(pdMS_TO_TICKS(250));
  }
  if (WiFi.status() == WL_CONNECTED) {
    // The channel matters: ESP-NOW nodes must be on the hotspot's channel to reach us.
    Serial.printf("wifi: connected, IP %s, %d dBm, channel %d\n", WiFi.localIP().toString().c_str(),
                  (int)WiFi.RSSI(), (int)WiFi.channel());
    startClock();
    return true;
  }
  Serial.printf("wifi: failed (status %d), retry in %lu s\n", (int)WiFi.status(),
                (unsigned long)(WIFI_RETRY_MS / 1000));
  return false;
}

// Keep WiFi up even when no packets arrive. Without this there is a deadlock: while the
// gateway is offline its radio sits on an arbitrary channel, the node follows the
// HOTSPOT's channel, no packet ever arrives, and nothing ever retries the connection.
static uint32_t lastWifiTryMs = 0;

static void keepWifiUp() {
  bool up = WiFi.status() == WL_CONNECTED;
  if (!up && millis() - lastWifiTryMs >= WIFI_RETRY_MS) {
    lastWifiTryMs = millis();
    up = ensureWifi();
  }
  if (up) xEventGroupSetBits(events, ST_WIFI_UP);
  else    xEventGroupClearBits(events, ST_WIFI_UP);
}

// ---------------------------------------------------------------- HTTPS
// POSTs a JSON body (or GETs, when body is null) to SUPABASE_URL + path. Returns the HTTP
// status, or a negative HTTPClient error (connection / TLS / timeout). The response body
// goes to *response.
// With a sink, a 200 response body is streamed into it instead (chunked encoding undone),
// so a long answer never has to fit in one String.
static int supabaseRequest(const char* path, const String* body, bool withUserToken,
                           const char* prefer, String* response, Stream* sink = nullptr,
                           const char* accept = nullptr) {
  http.setReuse(true);  // keep-alive: later requests reuse the open TLS connection
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(tls, String(SUPABASE_URL) + path)) return HTTPC_ERROR_CONNECTION_REFUSED;

  if (body) http.addHeader("Content-Type", "application/json");
  http.addHeader("apikey", SUPABASE_KEY);  // identifies the project (publishable key)
  if (withUserToken) {
    // Identifies the gateway USER: this is what RLS checks.
    http.addHeader("Authorization", "Bearer " + session.accessToken);
  }
  if (prefer) http.addHeader("Prefer", prefer);
  if (accept) http.addHeader("Accept", accept);

  int code = body ? http.POST(*body) : http.GET();
  if (sink && code == 200) {
    int n = http.writeToStream(sink);
    if (n < 0) code = n;
  } else if (response) {
    *response = (code > 0) ? http.getString() : String();
  }
  http.end();
  // A kept-alive socket can be dead (WiFi drop, server idle timeout): close it after any
  // connection-level error so the next request starts a fresh handshake.
  if (code < 0) tls.stop();
  return code;
}

// Short, secret-free description of a failed request for the log line.
static String describeError(int code, const String& body) {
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
static bool requestToken(const char* grantType, const String& body) {
  String path = String("/auth/v1/token?grant_type=") + grantType;
  String resp;
  int code = supabaseRequest(path.c_str(), &body, false, nullptr, &resp);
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

static bool login() {
  JsonDocument doc;
  doc["email"]    = GATEWAY_EMAIL;
  doc["password"] = GATEWAY_PASSWORD;
  String body;
  serializeJson(doc, body);
  return requestToken("password", body);
}

static bool refreshSession() {
  if (session.refreshToken.isEmpty()) return false;
  JsonDocument doc;
  doc["refresh_token"] = session.refreshToken;
  String body;
  serializeJson(doc, body);
  return requestToken("refresh_token", body);
}

// Refresh first (cheap, no password on the wire); fall back to a full login.
static bool renewSession() {
  if (refreshSession()) return true;
  session.clear();
  return login();
}

// Makes sure we hold a usable token. Login failures back off for LOGIN_RETRY_MS.
static bool ensureSession() {
  if (session.valid() && (int32_t)(session.expiresAtMs - millis()) > (int32_t)TOKEN_EARLY_REFRESH_MS) {
    return true;
  }
  if ((int32_t)(millis() - nextLoginAttemptMs) < 0) return false;  // still backing off
  bool ok = session.valid() ? renewSession() : login();
  if (!ok) nextLoginAttemptMs = millis() + LOGIN_RETRY_MS;
  return ok;
}

// ---------------------------------------------------------------- Upload
// NAN means "no value" (e.g. temperature probe unplugged). JSON has no NaN, and the
// column should say "missing", not a fake 0, so it becomes NULL.
static void putReal(JsonDocument& doc, const char* key, float value, float scale) {
  if (isnan(value) || isinf(value)) doc[key] = nullptr;
  else doc[key] = roundf(value * scale) / scale;
}

// UTC seconds -> "2026-12-05T08:00:00Z".
static void putTime(JsonDocument& doc, const char* key, uint32_t unix) {
  time_t t = unix;
  struct tm utc;
  gmtime_r(&t, &utc);
  char iso[24];
  strftime(iso, sizeof(iso), "%Y-%m-%dT%H:%M:%SZ", &utc);
  doc[key] = iso;
}

static String buildRow(const Reading& r) {
  const SensorPacket& p = r.packet;
  JsonDocument doc;
  doc["node_id"] = String("node") + p.node_id;
  doc["boot_id"] = p.boot_id;
  doc["seq"]     = p.seq;
  putReal(doc, "temp_c",      p.temp_c,      100);
  putReal(doc, "ph",          p.ph,          100);
  putReal(doc, "tds_ppm",     p.tds_ppm,     1);
  putReal(doc, "turbidity_v", r.turbidity_v, 1000);
  if (r.water_ok < 0) doc["water_ok"] = nullptr;      // unknown -> NULL, never a guess
  else                doc["water_ok"] = (r.water_ok == 1);
  // food_g (removed load cell) stays NULL.
  // measured_at: when the gateway received it, so a row re-sent from the outbox keeps its
  // real time. Unknown (no NTP yet) = left out, and the database default now() is used.
  if (r.measuredUnix) putTime(doc, "measured_at", r.measuredUnix);
  String body;
  serializeJson(doc, body);
  return body;
}

// Inserts one row into `table` (path "/rest/v1/<table>"). Returns the HTTP status or a
// negative error; *errText explains failures.
static int insertRow(const char* path, const String& body, String* errText) {
  if (!ensureSession()) { *errText = "skipped: not logged in"; return -1001; }

  String resp;
  // return=minimal: no row echoed back, a plain 201 is all we need.
  int code = supabaseRequest(path, &body, true, "return=minimal", &resp);
  if (code == 401) {
    // Token expired or revoked: renew once and retry the same row.
    Serial.println("  HTTP 401, renewing session");
    if (renewSession()) {
      code = supabaseRequest(path, &body, true, "return=minimal", &resp);
    } else {
      nextLoginAttemptMs = millis() + LOGIN_RETRY_MS;
    }
  }
  if (code != 201) *errText = describeError(code, resp);
  return code;
}

// ---------------------------------------------------------------- Store-and-forward (E4)
// What one upload attempt means for the row:
//   SENT  201 created, or 409 = (node_id, boot_id, seq) already in the table (the unique
//         index readings_unique_message), e.g. sent just before a reboot lost the pop.
//   RETRY network / TLS / timeout, not logged in, 401, 408, 429, 5xx: the cloud is the
//         problem, the row is fine -> keep it.
//   DROP  any other 4xx: the row itself is rejected (bad column, RLS), retrying won't help.
enum class Outcome { SENT, RETRY, DROP };

static Outcome classify(int code) {
  if (code == 201 || code == 409) return Outcome::SENT;
  if (code < 0 || code == 401 || code == 408 || code == 429 || code >= 500) return Outcome::RETRY;
  return Outcome::DROP;
}

static uint32_t cloudRetryAtMs = 0;  // while millis() is before this, don't try live rows

static bool cloudBackingOff() { return (int32_t)(millis() - cloudRetryAtMs) < 0; }

static Outcome tryUpload(const Reading& r, const char* who) {
  String err;
  int code = insertRow("/rest/v1/readings", buildRow(r), &err);
  Outcome o = classify(code);
  if (o == Outcome::RETRY) {
    xEventGroupClearBits(events, ST_CLOUD_OK);
    cloudRetryAtMs = millis() + CLOUD_RETRY_MS;
    Serial.printf("%s -> %s\n", who, err.c_str());
  } else {
    xEventGroupSetBits(events, ST_CLOUD_OK);  // the server answered: the cloud is up
    if (code == 201)      Serial.printf("%s -> HTTP 201\n", who);
    else if (code == 409) Serial.printf("%s -> already in the cloud (409)\n", who);
    else                  Serial.printf("%s -> %s, row rejected, dropped\n", who, err.c_str());
  }
  return o;
}

// Fills in measured_at for a row stored before NTP synced: rxMs is still a valid
// millis() if the gateway hasn't rebooted since (same gwBoot) and the clock is now set.
static void resolveTime(Reading& r, uint32_t gwBoot) {
  uint32_t now = unixNow();
  if (r.measuredUnix || !now || gwBoot != gatewayBootId) return;
  r.measuredUnix = now - (millis() - r.rxMs) / 1000;
}

static void toOutbox(const Reading& r, const char* who, const char* why) {
  if (outboxPush(r)) Serial.printf("%s -> %s, kept in outbox (%lu waiting)\n", who, why,
                                   (unsigned long)outboxCount());
  else               Serial.printf("%s -> %s, outbox full or flash error, LOST\n", who, why);
}

// A live row from uploadQueue: straight to the cloud when it's reachable, else the outbox.
static void handleLive(Reading r) {
  char who[56];
  describePacket(who, sizeof(who), r.packet, r.rssi);
  resolveTime(r, gatewayBootId);
  if (!r.measuredUnix && millis() - r.rxMs > MAX_UNTIMED_AGE_MS) {
    Serial.printf("%s -> stale and no clock yet, dropped\n", who);
    return;
  }
  // No WiFi or the cloud just failed: don't spend a 10-15 s timeout on every row.
  // keepWifiUp() and the backoff decide when to try again.
  if (WiFi.status() != WL_CONNECTED) { toOutbox(r, who, "no WiFi");          return; }
  if (cloudBackingOff())             { toOutbox(r, who, "cloud unreachable"); return; }
  if (tryUpload(r, who) == Outcome::RETRY) toOutbox(r, who, "upload failed");
}

// Re-sends the oldest outbox row. Returns true if it went (so the caller may send another).
static bool drainOne() {
  if (outboxCount() == 0 || WiFi.status() != WL_CONNECTED || cloudBackingOff()) return false;
  Reading r;
  uint32_t gwBoot;
  if (!outboxPeek(r, gwBoot)) return false;
  char who[64];
  describePacket(who, sizeof(who) - 8, r.packet, r.rssi);
  strncat(who, " [outbox]", sizeof(who) - strlen(who) - 1);
  resolveTime(r, gwBoot);
  if (!r.measuredUnix) {
    // Stored before NTP ever synced, and the gateway rebooted since: its time is lost.
    Serial.printf("%s -> no timestamp, dropped\n", who);
    outboxPop();
    return true;
  }
  Outcome o = tryUpload(r, who);
  if (o == Outcome::RETRY) return false;  // stays first in line; backoff is now running
  outboxPop();
  if (outboxCount() == 0) Serial.println("outbox: empty, all buffered rows sent");
  return true;
}

// ---------------------------------------------------------------- Alerts (Discord)
// raiseAlert() may run in any task: it only formats the text and queues it. The network
// task sends it to public.alerts; a database trigger posts it to Discord.
void raiseAlert(uint8_t nodeId, const char* kind, const char* severity, const char* title,
                const char* fmt, ...) {
  Alert a{};
  a.node_id = nodeId;
  snprintf(a.kind, sizeof(a.kind), "%s", kind);
  snprintf(a.severity, sizeof(a.severity), "%s", severity);
  snprintf(a.title, sizeof(a.title), "%s", title);
  va_list args;
  va_start(args, fmt);
  vsnprintf(a.detail, sizeof(a.detail), fmt, args);
  va_end(args);
  a.raisedUnix = unixNow();
  Serial.printf("alert [%s] %s: %s\n", a.severity, a.title, a.detail);
  if (xQueueSend(alertQueue, &a, 0) != pdTRUE) Serial.println("alert: queue full, not sent");
}

static String buildAlert(const Alert& a) {
  JsonDocument doc;
  if (a.node_id) doc["node_id"] = String("node") + a.node_id;
  else           doc["node_id"] = nullptr;
  doc["kind"]     = a.kind;
  doc["severity"] = a.severity;
  doc["title"]    = a.title;
  doc["detail"]   = a.detail;
  if (a.raisedUnix) putTime(doc, "created_at", a.raisedUnix);  // a late send keeps its real time
  String body;
  serializeJson(doc, body);
  return body;
}

// Sends the oldest queued alert. It leaves the queue only once the cloud has it (or
// rejected it for good), so a cloud outage just delays it. Same outcomes as readings.
static void sendOneAlert() {
  Alert a;
  if (WiFi.status() != WL_CONNECTED || cloudBackingOff()) return;
  if (xQueuePeek(alertQueue, &a, 0) != pdTRUE) return;
  String err;
  int code = insertRow("/rest/v1/alerts", buildAlert(a), &err);
  Outcome o = classify(code);
  if (o == Outcome::RETRY) {
    xEventGroupClearBits(events, ST_CLOUD_OK);
    cloudRetryAtMs = millis() + CLOUD_RETRY_MS;
    Serial.printf("alert \"%s\" -> %s, will retry\n", a.title, err.c_str());
    return;
  }
  xEventGroupSetBits(events, ST_CLOUD_OK);
  xQueueReceive(alertQueue, &a, 0);
  if (code == 201) Serial.printf("alert \"%s\" -> sent (Discord via Supabase)\n", a.title);
  else             Serial.printf("alert \"%s\" -> %s, rejected, dropped\n", a.title, err.c_str());
}

// ---------------------------------------------------------------- AI verdict (meal check)
// "2026-12-04T14:30:12.123456+00:00" (PostgREST timestamptz) -> UTC seconds, 0 if unreadable.
// Written out by hand: newlib on the ESP32 has no timegm().
static uint32_t parseTimestamp(const char* s) {
  int y, mo, d, h, mi, sec;
  if (!s || sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &sec) != 6) return 0;
  const char* p = s + 19;
  while (*p == '.' || isdigit((unsigned char)*p)) p++;  // fractional seconds
  long offset = 0;
  if (*p == '+' || *p == '-') {
    int oh = 0, om = 0;
    sscanf(p + 1, "%2d:%2d", &oh, &om);
    offset = (*p == '-' ? -1L : 1L) * (oh * 3600L + om * 60L);
  }
  // Days since 1970-01-01 for a Gregorian date (H. Hinnant's days_from_civil).
  y -= mo <= 2;
  long era = y / 400;
  long yoe = y - era * 400;
  long doy = (153L * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long days = era * 146097 + doe - 719468;
  return (uint32_t)(days * 86400L + h * 3600L + mi * 60L + sec - offset);
}

// Answers control's REQ_AI_FETCH: newest LAPTOP ai_results row for the feed node -> aiBox.
// The gateway's own on-board rows (model "...-esp32") are skipped: this is the backup path.
// Judging it (status, age) is control's job; this only reports what the table says.
static void fetchAiVerdict() {
  AiVerdict v;
  String resp;
  int code = 0;
  if (WiFi.status() != WL_CONNECTED) {
    snprintf(v.error, sizeof(v.error), "no WiFi");
  } else if (!ensureSession()) {
    snprintf(v.error, sizeof(v.error), "not logged in to Supabase");
  } else {
    char path[160];
    snprintf(path, sizeof(path), "/rest/v1/ai_results?select=status,created_at&node_id=eq.node%u"
             "&model=not.like.*-esp32&order=created_at.desc&limit=1", FEED_NODE_ID);
    code = supabaseRequest(path, nullptr, true, nullptr, &resp);
    JsonDocument doc;
    if (code != 200) {
      snprintf(v.error, sizeof(v.error), "%s", describeError(code, resp).c_str());
    } else if (deserializeJson(doc, resp) != DeserializationError::Ok || !doc.is<JsonArray>()) {
      snprintf(v.error, sizeof(v.error), "unexpected response");
    } else {
      v.fetched = true;
      if (doc.size() > 0) {  // an empty array = no verdict for this node yet
        snprintf(v.status, sizeof(v.status), "%s", doc[0]["status"] | "");
        v.createdUnix = parseTimestamp(doc[0]["created_at"] | "");
      }
    }
  }
  xQueueOverwrite(aiBox, &v);
  xEventGroupSetBits(events, EVT_AI_FETCHED);
  Serial.printf("ai: fetch %s\n", v.fetched ? (v.status[0] ? v.status : "(no row)") : v.error);
}

// ---------------------------------------------------------------- On-board AI warm start
// Once after boot: the last 11 minutes of readings (all nodes) as CSV, newest first, parsed
// line by line as they stream in. ai.cpp replays them so verdicts continue at the next
// minute instead of after ~9 minutes of "unavailable" (see gateway.h AiRow).
// A line: node1,"2026-12-07 11:03:05+00",28.56,6.88,104,2.443   (empty field = NULL)
class CsvRows : public Stream {
 public:
  CsvRows(AiRow* rows, int cap) : rows_(rows), cap_(cap) {}
  int n = 0;
  size_t write(uint8_t c) override {
    if (c == '\n') { endLine(); return 1; }
    if (c != '\r' && c != '"' && len_ < sizeof(line_) - 1) line_[len_++] = (char)c;
    return 1;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  void finish() { if (len_) endLine(); }

 private:
  void endLine() {
    line_[len_] = 0;
    len_ = 0;
    if (header_) { header_ = false; return; }  // node_id,measured_at,...
    if (n >= cap_ || strncmp(line_, "node", 4) != 0) return;
    char* field[6];
    int nf = 0;
    for (char* p = line_; nf < 6; ) {
      field[nf++] = p;
      p = strchr(p, ',');
      if (!p) break;
      *p++ = 0;
    }
    if (nf != 6) return;
    if (strlen(field[1]) > 10) field[1][10] = 'T';  // "2026-12-07 11:03:05+00" -> ISO
    AiRow& r = rows_[n];
    r.node_id = (uint8_t)atoi(field[0] + 4);
    r.unix    = parseTimestamp(field[1]);
    for (int s = 0; s < 4; s++) r.raw[s] = field[2 + s][0] ? strtof(field[2 + s], nullptr) : NAN;
    if (r.unix) n++;
  }
  AiRow* rows_;
  int    cap_;
  char   line_[96];
  size_t len_ = 0;
  bool   header_ = true;
};

static uint32_t nextRestoreTryMs = 0;

static void restoreAiHistory() {
  if (!aiRestoreWanted() || (int32_t)(millis() - nextRestoreTryMs) < 0) return;
  uint32_t now = unixNow();
  if (!now || WiFi.status() != WL_CONNECTED || cloudBackingOff() || !ensureSession()) return;
  nextRestoreTryMs = millis() + 10000;
  AiRow* rows = new (std::nothrow) AiRow[AI_RESTORE_MAX_ROWS];  // ~10 KB, only for this call
  if (!rows) {
    Serial.println("ai: warm start: not enough memory");
    aiRestore(nullptr, -1);
    return;
  }
  time_t since = aiRestoreSince(now);
  struct tm utc;
  gmtime_r(&since, &utc);
  char iso[24], path[200];
  strftime(iso, sizeof(iso), "%Y-%m-%dT%H:%M:%SZ", &utc);
  snprintf(path, sizeof(path), "/rest/v1/readings?select=node_id,measured_at,temp_c,ph,tds_ppm,"
           "turbidity_v&measured_at=gte.%s&order=measured_at.desc&limit=%d", iso, AI_RESTORE_MAX_ROWS);
  CsvRows csv(rows, AI_RESTORE_MAX_ROWS);
  String err;
  int code = supabaseRequest(path, nullptr, true, nullptr, &err, &csv, "text/csv");
  if (code == 200) {
    csv.finish();
    for (int i = 0, j = csv.n - 1; i < j; i++, j--) { AiRow t = rows[i]; rows[i] = rows[j]; rows[j] = t; }
    aiRestore(rows, csv.n);  // oldest first
  } else {
    Serial.printf("ai: warm start fetch failed (%s), retry in 10 s\n", describeError(code, err).c_str());
  }
  delete[] rows;
}

// ---------------------------------------------------------------- On-board AI verdicts
// One row per node per minute into ai_results, so the dashboard shows the on-board model
// (model "v4-esp32") and it can be compared with the laptop's rows. A verdict is only
// useful for ~2 minutes, so a failed send is dropped, never buffered or retried.
static void sendOneAiResult() {
  EdgeAiResult v;
  if (xQueueReceive(aiQueue, &v, 0) != pdTRUE) return;
  if (WiFi.status() != WL_CONNECTED || cloudBackingOff()) return;
  JsonDocument doc;
  doc["node_id"] = String("node") + v.node_id;
  putTime(doc, "minute", v.minuteUnix);
  putTime(doc, "created_at", v.madeUnix);
  doc["status"] = v.status;
  if (isnan(v.score)) doc["score"] = nullptr;
  else                doc["score"] = roundf(v.score * 1000) / 1000;
  doc["thr"]        = roundf(aiThreshold() * 1000) / 1000;
  doc["data_age_s"] = roundf(v.dataAgeS * 10) / 10;
  doc["model"]      = aiModelName();
  String body, err;
  serializeJson(doc, body);
  int code = insertRow("/rest/v1/ai_results", body, &err);
  if (code != 201) Serial.printf("ai: node%u verdict not uploaded: %s\n", v.node_id, err.c_str());
}

void networkTask(void*) {
  lastWifiTryMs = millis();
  ensureWifi();  // first connect right away, not after WIFI_RETRY_MS
  Reading r;
  for (;;) {
    // A meal is waiting on this answer, so it goes before any upload.
    if (xEventGroupGetBits(events) & REQ_AI_FETCH) {
      xEventGroupClearBits(events, REQ_AI_FETCH);
      fetchAiVerdict();
    }
    restoreAiHistory();  // once after boot (on-board AI warm start)
    sendOneAlert();  // rare and important: one per pass, ahead of the readings
    sendOneAiResult();  // about one per node per minute
    // Live rows first. While the outbox has rows to send, only peek at the queue
    // (short wait) so the backlog drains quickly; otherwise sleep up to a second.
    TickType_t wait = (outboxCount() && !cloudBackingOff() && WiFi.status() == WL_CONNECTED)
                          ? pdMS_TO_TICKS(10) : pdMS_TO_TICKS(1000);
    if (xQueueReceive(uploadQueue, &r, wait) == pdTRUE) handleLive(r);
    else                                                drainOne();
    keepWifiUp();
    otaPoll();  // E6: answer an OTA upload request (blocks this task during the transfer)
  }
}
