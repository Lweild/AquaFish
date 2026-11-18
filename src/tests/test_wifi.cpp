// Bench test: is the ESP32 WiFi radio working?
// No wiring needed. Use a phone hotspot set to 2.4 GHz.
// Step 1 scans for networks (proves the radio can receive).
// Step 2 connects to the hotspot (proves it can join a network).
#include <Arduino.h>
#include <WiFi.h>

// Hotspot name and password come from include/secrets.h (git-ignored).
// First time: copy include/secrets.example.h to include/secrets.h and edit it.
#include "secrets.h"

constexpr uint32_t CONNECT_TIMEOUT_MS = 15000;

const char* statusText(wl_status_t status) {
  switch (status) {
    case WL_CONNECTED:       return "CONNECTED";
    case WL_NO_SSID_AVAIL:   return "NO_SSID_AVAIL (hotspot not found: wrong name, or it is 5 GHz)";
    case WL_CONNECT_FAILED:  return "CONNECT_FAILED (usually a wrong password)";
    case WL_CONNECTION_LOST: return "CONNECTION_LOST";
    case WL_DISCONNECTED:    return "DISCONNECTED";
    case WL_IDLE_STATUS:     return "IDLE";
    default:                 return "UNKNOWN";
  }
}

void scanNetworks() {
  Serial.println("[1/2] scanning...");
  int found = WiFi.scanNetworks();
  if (found <= 0) {
    Serial.println("  no networks seen. If other devices see WiFi here, the radio or antenna is suspect.");
    return;
  }
  bool targetSeen = false;
  for (int i = 0; i < found; i++) {
    Serial.printf("  %-32s  %4d dBm  ch %d\n",
                  WiFi.SSID(i).c_str(), (int)WiFi.RSSI(i), (int)WiFi.channel(i));
    if (WiFi.SSID(i) == WIFI_SSID) targetSeen = true;
  }
  Serial.printf("  => %d networks seen, radio can receive. \"%s\" %s\n",
                found, WIFI_SSID, targetSeen ? "FOUND" : "NOT in the list");
  WiFi.scanDelete();
}

void connectToHotspot() {
  Serial.printf("[2/2] connecting to \"%s\"", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  uint32_t startedAt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startedAt < CONNECT_TIMEOUT_MS) {
    Serial.print(".");
    delay(500);
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("  => PASS: connected, IP %s, signal %d dBm\n",
                  WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
  } else {
    Serial.printf("  => FAIL: %s\n", statusText(WiFi.status()));
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n[test_wifi] start");
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(100);
  scanNetworks();
  connectToHotspot();
}

void loop() {
  Serial.printf("status: %s\n", statusText(WiFi.status()));
  delay(5000);
}
