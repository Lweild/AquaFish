// AquaFish GATEWAY
// Receives SensorPacket from nodes, reads its own sensors (turbidity, water level),
// controls the servo feeder, runs AI, uploads to Supabase, sends notifications.
//
// STEP 3 (current, E1): the work runs in four FreeRTOS tasks, see gateway.h for the picture.
//   control.cpp  feeding decisions, servo, stop / maintenance   (highest priority)
//   ingest.cpp   ESP-NOW packets -> duplicate filter -> upload queue
//   sensing.cpp  the gateway's own sensors, once a second
//   network.cpp  WiFi + Supabase over HTTPS                      (may block for seconds)
// This file only creates them, then runs a small serial console in loop().
// Meals (console "meal", meal.cpp): fresh data, fish profile, water level and the AI
// verdict must all pass; then the meal is recorded in NVS and the servo moves one portion.
// Sensing reads turbidity + the water level strip and prints them (console "watch").
// E4: nodes get an ACK per packet, duplicates are dropped (ingest.cpp), and rows the cloud
// can't take wait in internal flash (buffer.cpp) until it is back.
// Meals run on a schedule kept in NVS (console "sched 08:00 18:00", schedule.cpp); "meal"
// runs one now. Skipped / missed / served meals, stops and water-level changes become
// caretaker alerts: public.alerts -> database trigger -> Discord (supabase/alerts.sql).
// E7: the AI runs on this board (ai.cpp + ai_core.h + generated ai_model.h): every finished
// minute of node data is scored here. Console "ai" shows it; "ai laptop" falls back to the
// laptop model (ai/predict.py) for the meal check, "ai edge" switches back.
// E6: OTA over WiFi (ota.cpp, `pio run -e gateway_ota -t upload`). An upload switches on
// maintenance mode (no meals) by itself; console "maint" switches it by hand.
#include "gateway.h"
#include <WiFi.h>
#include <Preferences.h>
#include <esp_mac.h>

QueueHandle_t      rxQueue     = nullptr;
QueueHandle_t      uploadQueue = nullptr;
QueueHandle_t      gwBox       = nullptr;
QueueHandle_t      nodeBox     = nullptr;
QueueHandle_t      aiBox       = nullptr;
QueueHandle_t      edgeAiBox   = nullptr;
QueueHandle_t      aiQueue     = nullptr;
QueueHandle_t      alertQueue  = nullptr;
QueueHandle_t      schedBox    = nullptr;
EventGroupHandle_t events      = nullptr;
TaskHandle_t       hControl = nullptr, hIngest = nullptr, hSensing = nullptr, hNetwork = nullptr;
uint32_t           gatewayBootId = 0;

// boot_id = how many times this gateway has booted, kept in NVS flash.
// Used by simulated nodes. Stays below 2^31: readings.boot_id is a signed Postgres integer.
static uint32_t nextBootId() {
  Preferences prefs;
  prefs.begin("aquafish", false);
  uint32_t id = (prefs.getUInt("boot_id", 0) + 1) & 0x7FFFFFFF;
  prefs.putUInt("boot_id", id);
  prefs.end();
  return id;
}

static void startTask(TaskFunction_t fn, const char* name, uint32_t stack, UBaseType_t prio,
                      TaskHandle_t* handle) {
  if (xTaskCreatePinnedToCore(fn, name, stack, nullptr, prio, handle, APP_CORE) != pdPASS) {
    Serial.printf("[gateway] could not start task %s (out of memory?)\n", name);
  }
}

// ---------------------------------------------------------------- Serial console
// Lets you trigger events by hand until the meal schedule and OTA (E6) exist (the BOOT
// button is the hardware stop; "stop" here does the same thing), and prints the evidence for E1: every task's priority, core and unused stack.
static void printTaskReport() {
  struct { const char* name; TaskHandle_t h; } tasks[] = {
    {"control", hControl}, {"ingest", hIngest}, {"sensing", hSensing},
    {"network", hNetwork}, {"console", xTaskGetCurrentTaskHandle()},
  };
  Serial.println("task      prio  core  stack never used");
  for (auto& t : tasks) {
    if (!t.h) continue;
    Serial.printf("%-8s  %4u  %4d  %6u B\n", t.name, (unsigned)uxTaskPriorityGet(t.h),
                  (int)xTaskGetCoreID(t.h), (unsigned)uxTaskGetStackHighWaterMark(t.h));
  }
  Serial.printf("queues: rx %u/%u, upload %u/%u\n",
                (unsigned)uxQueueMessagesWaiting(rxQueue), (unsigned)RX_QUEUE_LEN,
                (unsigned)uxQueueMessagesWaiting(uploadQueue), (unsigned)UPLOAD_QUEUE_LEN);
  uint32_t now = unixNow();
  Serial.printf("outbox: %lu rows waiting in flash | clock: %s\n", (unsigned long)outboxCount(),
                now ? "NTP synced" : "not synced yet");
  Serial.printf("fish profile: %s | AI for meals: %s\n", currentFish().name,
                aiUseEdge() ? "on-board (E7)" : "laptop (backup)");
  EventBits_t b = xEventGroupGetBits(events);
  Serial.printf("state: wifi %s, cloud %s, maintenance %s, feeding %s, servo %s\n",
                (b & ST_WIFI_UP) ? "up" : "down", (b & ST_CLOUD_OK) ? "ok" : "failing/unknown",
                (b & ST_MAINTENANCE) ? "ON" : "off", (b & ST_FEED_PAUSED) ? "PAUSED" : "enabled",
                (b & ST_SERVO_MOVING) ? "moving" : "still");
}

static void printHelp() {
  Serial.println("console: tasks | stop | meal | check | resume | feed | fish [name] | sched [HH:MM ...|off] | ai [edge|laptop] | watch | maint | help");
}

static void handleCommand(const String& cmd) {
  if      (cmd == "tasks")  printTaskReport();
  else if (cmd == "stop")   xEventGroupSetBits(events, CMD_STOP);    // same as the BOOT button
  else if (cmd == "meal")   xEventGroupSetBits(events, CMD_MEAL);    // one meal now (with all checks)
  else if (cmd == "resume") xEventGroupSetBits(events, CMD_RESUME);
  else if (cmd == "feed")   xEventGroupSetBits(events, CMD_TEST_FEED); // one portion, no checks
  else if (cmd == "check")  xEventGroupSetBits(events, CMD_CHECK);   // meal checks, never feeds
  else if (cmd == "fish")   printFishList();
  else if (cmd.startsWith("fish ")) {
    String name = cmd.substring(5);
    name.trim();
    if (selectFish(name.c_str())) Serial.printf("console: fish profile now %s\n", currentFish().name);
    else                          printFishList();
  }
  else if (cmd == "sched" || cmd.startsWith("sched ")) {
    // Control owns the schedule: hand it the text, it parses, saves and prints.
    char text[SCHED_TEXT_LEN] = "";
    String args = cmd.substring(5);
    args.trim();
    snprintf(text, sizeof(text), "%s", args.c_str());
    xQueueOverwrite(schedBox, text);
    xEventGroupSetBits(events, CMD_SCHED);
  }
  else if (cmd == "ai")        aiPrintStatus();
  else if (cmd == "ai edge")   aiSetSource(true);    // meal check uses the on-board model (E7)
  else if (cmd == "ai laptop") aiSetSource(false);   // backup: ai/predict.py rows in ai_results
  else if (cmd == "watch") {
    watchSensors = !watchSensors;
    Serial.printf("console: live sensor print %s\n", watchSensors ? "ON" : "off");
  }
  else if (cmd == "maint") {                                         // stands in for OTA (E6)
    bool on = !(xEventGroupGetBits(events) & ST_MAINTENANCE);
    if (on) xEventGroupSetBits(events, ST_MAINTENANCE);
    else    xEventGroupClearBits(events, ST_MAINTENANCE);
    Serial.printf("console: maintenance mode %s\n", on ? "ON (feeding halted)" : "off");
    raiseAlert(0, "maintenance", "info", on ? "Maintenance mode ON: feeding halted" : "Maintenance mode off",
               "%s", on ? "scheduled meals are skipped until maintenance ends"
                        : "scheduled meals run again (if feeding is not paused)");
  }
  else printHelp();
}

// ---------------------------------------------------------------- Start-up
void setup() {
  Serial.begin(115200);
  delay(300);
  gatewayBootId = nextBootId();

  // Everything the tasks share exists before any task (or the radio callback) can use it.
  rxQueue     = xQueueCreate(RX_QUEUE_LEN, sizeof(RxItem));
  uploadQueue = xQueueCreate(UPLOAD_QUEUE_LEN, sizeof(Reading));
  gwBox       = xQueueCreate(1, sizeof(GatewaySensors));
  nodeBox     = xQueueCreate(1, sizeof(NodeLatest));
  aiBox       = xQueueCreate(1, sizeof(AiVerdict));
  edgeAiBox   = xQueueCreate(1, sizeof(EdgeAiResult));
  aiQueue     = xQueueCreate(AI_QUEUE_LEN, sizeof(EdgeAiResult));
  alertQueue  = xQueueCreate(ALERT_QUEUE_LEN, sizeof(Alert));
  schedBox    = xQueueCreate(1, SCHED_TEXT_LEN);
  events      = xEventGroupCreate();
  if (!rxQueue || !uploadQueue || !gwBox || !nodeBox || !aiBox || !edgeAiBox || !aiQueue ||
      !alertQueue || !schedBox || !events) {
    Serial.println("[gateway] out of memory creating queues, halted");
    for (;;) vTaskDelay(portMAX_DELAY);
  }

  WiFi.mode(WIFI_STA);
  // Modem sleep makes the radio doze between AP beacons and miss ESP-NOW frames.
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  Serial.printf("\n[gateway] step 3: FreeRTOS tasks, boot_id=%lu\n", (unsigned long)gatewayBootId);
  // Nodes need this MAC (secrets.h GATEWAY_MAC) to unicast with a delivery ACK.
  // Read from eFuse: WiFi.macAddress() returns zeros until the driver has fully started.
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  Serial.printf("[gateway] MAC %02x:%02x:%02x:%02x:%02x:%02x  (secrets.h: #define GATEWAY_MAC "
                "{0x%02x, 0x%02x, 0x%02x, 0x%02x, 0x%02x, 0x%02x})\n",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  otaReportBoot();  // after alertQueue exists: an OTA boot raises an alert
  networkSetup();
  aiSetup();  // before ingest starts feeding it: NVS source + self-test against scikit-learn
  if (!startEspNow()) Serial.println("link: ESP-NOW init failed");

  startTask(controlTask, "control", STACK_CONTROL, PRIO_CONTROL, &hControl);
  stopButtonSetup();  // after `events` and controlTask exist: the ISR sets a bit control waits on
  startTask(sensingTask, "sensing", STACK_SENSING, PRIO_SENSING, &hSensing);
  startTask(ingestTask,  "ingest",  STACK_INGEST,  PRIO_INGEST,  &hIngest);
  startTask(networkTask, "network", STACK_NETWORK, PRIO_NETWORK, &hNetwork);
  printHelp();
}

// Arduino's loopTask (core 1, priority 1) is now just the console.
void loop() {
  static String line;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      line.trim();
      if (line.length()) handleCommand(line);
      line = "";
    } else if (line.length() < 48) {  // "sched 07:00 12:00 17:00 21:00" fits
      line += c;
    }
  }
  vTaskDelay(pdMS_TO_TICKS(20));
}
