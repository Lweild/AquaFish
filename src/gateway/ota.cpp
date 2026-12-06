// OTA firmware update (E6), gateway only.
// The network task calls otaPoll() on every pass: once WiFi is up it starts ArduinoOTA
// (UDP 3232 + mDNS "aquafish-gw.local"), then answers upload requests from
//   pio run -e gateway_ota -t upload
// An update writes the new image into the OTHER app slot (min_spiffs.csv keeps two), so a
// failed or cut-off upload leaves the running firmware untouched.
// Maintenance mode: the moment an upload starts, ST_MAINTENANCE is set, and control
// refuses meals while it is set. An update never starts while the servo is turning.
// The NEW firmware reports the update: an NVS flag set just before the reboot becomes a
// "Firmware updated over the air" alert (Discord) at the next boot.
#include "gateway.h"
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include "secrets.h"  // OTA_PASSWORD (git-ignored, never printed)

static const char* OTA_HOSTNAME = "aquafish-gw";

#ifdef OTA_PASSWORD
static bool started          = false;
static bool weSetMaintenance = false;  // so a failed update doesn't end a manual "maint"
static int  lastTenth        = -1;

static void onStart() {
  weSetMaintenance = !(xEventGroupGetBits(events) & ST_MAINTENANCE);
  xEventGroupSetBits(events, ST_MAINTENANCE);
  lastTenth = -1;
  Serial.println("ota: update started -> maintenance mode ON, feeding halted");
}

static void onProgress(unsigned int done, unsigned int total) {
  int tenth = total ? (int)(10ULL * done / total) : 0;
  if (tenth != lastTenth) {
    lastTenth = tenth;
    Serial.printf("ota: %d%%\n", tenth * 10);
  }
}

static void onEnd() {
  Preferences prefs;
  prefs.begin("aquafish", false);
  prefs.putBool("ota_done", true);
  prefs.end();
  Serial.println("ota: new firmware written and verified, rebooting into it");
}

static void onError(ota_error_t error) {
  const char* why = error == OTA_AUTH_ERROR    ? "wrong password"
                  : error == OTA_BEGIN_ERROR   ? "not enough space"
                  : error == OTA_CONNECT_ERROR ? "could not connect back to the PC (firewall?)"
                  : error == OTA_RECEIVE_ERROR ? "transfer cut off"
                  : error == OTA_END_ERROR     ? "image check failed"
                                               : "unknown";
  Serial.printf("ota: failed (%s), the old firmware keeps running\n", why);
  if (weSetMaintenance) xEventGroupClearBits(events, ST_MAINTENANCE);
  weSetMaintenance = false;
}
#endif

// setup(): which firmware is running, and whether it arrived over the air.
void otaReportBoot() {
  // MD5 of the running image: changes with every build, so it proves the update landed.
  String md5 = ESP.getSketchMD5();
  Serial.printf("[gateway] firmware %s, image md5 %.8s\n", FW_VERSION, md5.c_str());
#ifdef OTA_PASSWORD
  Preferences prefs;
  prefs.begin("aquafish", false);
  bool updated = prefs.getBool("ota_done", false);
  if (updated) prefs.remove("ota_done");
  prefs.end();
  if (updated) {
    raiseAlert(0, "maintenance", "info", "Firmware updated over the air",
               "now running %s (image md5 %.8s); maintenance mode ended", FW_VERSION, md5.c_str());
  }
#else
  Serial.println("ota: disabled (no OTA_PASSWORD in include/secrets.h)");
#endif
}

// networkTask, every pass. Only this task uses WiFi, so ArduinoOTA lives here too.
// During an upload ArduinoOTA.handle() blocks this task for the transfer (~20-30 s);
// control, ingest and sensing keep running.
void otaPoll() {
#ifdef OTA_PASSWORD
  if (WiFi.status() != WL_CONNECTED) return;
  if (!started) {
    ArduinoOTA.setHostname(OTA_HOSTNAME);
    ArduinoOTA.setPassword(OTA_PASSWORD);
    ArduinoOTA.onStart(onStart).onProgress(onProgress).onEnd(onEnd).onError(onError);
    ArduinoOTA.begin();
    started = true;
    Serial.printf("ota: ready at %s.local / %s (pio run -e gateway_ota -t upload)\n",
                  OTA_HOSTNAME, WiFi.localIP().toString().c_str());
    return;
  }
  if (xEventGroupGetBits(events) & ST_SERVO_MOVING) return;  // never start mid-portion
  ArduinoOTA.handle();
#endif
}
