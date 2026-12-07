// Control task: the only code allowed to start a meal or move the servo. It sleeps on the
// event group and wakes the moment a command bit is set (stop button ISR (E2), serial
// console, later OTA (E6)), and at least once a second to run the meal schedule.
// Every skipped, missed, served or interrupted meal and every stop sends a caretaker
// alert (raiseAlert -> public.alerts -> Discord).
#include "gateway.h"
#include "pins.h"
#include <freertos/timers.h>

// ---------------------------------------------------------------- Stop button (E2)
// Interrupt on the falling edge (button pressed). The ISR does the bare minimum: (re)start
// a 30 ms one-shot FreeRTOS timer and return. When the timer fires (in the FreeRTOS timer
// task, not in the ISR) it reads the pin: still LOW = a real press -> set CMD_STOP; HIGH
// again = a glitch -> ignored. The real work (stop servo, pause feeding, alert) happens in
// controlTask, which is blocked on the event group and wakes up because of CMD_STOP.
// Why the 30 ms check: GPIO0 (BOOT) is wired to the USB chip's DTR line through the
// auto-reset circuit. Opening a serial monitor (or plugging USB in) wiggles DTR/RTS and
// pulls GPIO0 low for a moment, which looked exactly like a press. A finger holds the
// button far longer than 30 ms; the DTR/RTS glitch is over in a few ms.
// xTimerResetFromISR() is the ISR-safe version; `woken` says whether a higher-priority
// task is now ready, so portYIELD_FROM_ISR switches to it immediately. Bounce (one press =
// several edges) only restarts the timer, so one press still gives one check.
constexpr uint32_t STOP_CONFIRM_MS = 30;
static TimerHandle_t stopConfirmTimer = nullptr;

static void IRAM_ATTR onStopButton() {
  BaseType_t woken = pdFALSE;
  xTimerResetFromISR(stopConfirmTimer, &woken);
  portYIELD_FROM_ISR(woken);
}

static void onStopConfirm(TimerHandle_t) {
  if (digitalRead(PIN_STOP_BUTTON) == LOW) {
    xEventGroupSetBits(events, CMD_STOP);
  } else {
    Serial.println("control: short glitch on the BOOT pin ignored (serial port opened?), not a stop");
  }
}

void stopButtonSetup() {
  stopConfirmTimer = xTimerCreate("stopConfirm", pdMS_TO_TICKS(STOP_CONFIRM_MS), pdFALSE,
                                  nullptr, onStopConfirm);
  pinMode(PIN_STOP_BUTTON, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_STOP_BUTTON), onStopButton, FALLING);
}

// ---------------------------------------------------------------- Feeder servo
// Same LEDC (PWM hardware) setup as src/tests/test_servo.cpp. The signal is only on
// during a portion: between meals the servo is limp (no buzzing, no current), and at
// boot nothing moves, so a horn left half-way by a power loss stays put until someone
// inspects it (spec: never auto-repeat or compensate a meal).
//
// PLACEHOLDERS: one portion = go to SERVO_DUMP_DEG, hold, come back to SERVO_REST_DEG.
// Measure the real values on the feeder with test_servo (see docs/WIRING.md checklist).
constexpr int      SERVO_REST_DEG  = 180;  // hopper closed (rest position)
constexpr int      SERVO_DUMP_DEG  = 60;   // hopper open, one portion falls (120 deg swing)
constexpr uint32_t SERVO_HOLD_MS   = 1000;  // time held open (includes the ~0.35 s trip out)
constexpr uint32_t SERVO_RETURN_MS = 600;  // a 120 deg trip back takes ~0.35 s; signal stays on until then

constexpr uint32_t SERVO_HZ        = 50;                    // one pulse every 20 ms
constexpr uint32_t SERVO_PERIOD_US = 1000000 / SERVO_HZ;
constexpr uint8_t  SERVO_RES_BITS  = 14;
constexpr uint32_t SERVO_MIN_US    = 500;                   // pulse at 0 deg, as in test_servo
constexpr uint32_t SERVO_MAX_US    = 2400;                  // pulse at 180 deg

static bool servoSignalOn = false;  // only controlTask touches it, so no lock needed

static void servoWrite(int deg) {
  if (!servoSignalOn) {
    ledcAttach(PIN_SERVO, SERVO_HZ, SERVO_RES_BITS);
    servoSignalOn = true;
  }
  uint32_t us = map(constrain(deg, 0, 180), 0, 180, SERVO_MIN_US, SERVO_MAX_US);
  ledcWrite(PIN_SERVO, (uint64_t)us * ((1u << SERVO_RES_BITS) - 1) / SERVO_PERIOD_US);
}

// Cuts the signal: the servo goes limp and stays where it is.
static void stopServo() {
  if (servoSignalOn) {
    ledcDetach(PIN_SERVO);
    pinMode(PIN_SERVO, OUTPUT);
    digitalWrite(PIN_SERVO, LOW);
    servoSignalOn = false;
  }
  xEventGroupClearBits(events, ST_SERVO_MOVING);
}

// Waits `ms`, but returns false the moment CMD_STOP is set. Not delay(): a delay would
// make the stop button useless during the one moment it matters. The bit is left set
// (clearOnExit = pdFALSE) so the main loop below still handles the stop as usual.
static bool waitUnlessStopped(uint32_t ms) {
  EventBits_t b = xEventGroupWaitBits(events, CMD_STOP, pdFALSE, pdFALSE, pdMS_TO_TICKS(ms));
  return !(b & CMD_STOP);
}

// Moves exactly one portion. Returns true if it finished, false if stopped part-way.
// Proves only that the servo was commanded, not that food fell (there is no load cell).
static bool feedOnePortion() {
  if (xEventGroupGetBits(events) & CMD_STOP) return false;  // stop arrived just before
  xEventGroupSetBits(events, ST_SERVO_MOVING);               // sensing skips the ADC now
  Serial.println("control: servo portion start");
  servoWrite(SERVO_DUMP_DEG);
  bool done = waitUnlessStopped(SERVO_HOLD_MS);
  if (done) {
    servoWrite(SERVO_REST_DEG);
    done = waitUnlessStopped(SERVO_RETURN_MS);
  }
  stopServo();
  Serial.printf("control: servo portion %s\n", done ? "done" : "STOPPED part-way");
  return done;
}

// Spec: a skipped or interrupted meal pauses auto-feeding until a human re-enables it.
// Saved in NVS too, so a reboot can't quietly turn feeding back on.
// The caller sends the caretaker alert: it knows what happened.
static void pauseFeeding(const char* why) {
  xEventGroupSetBits(events, ST_FEED_PAUSED);
  savePaused(true, why);
  Serial.printf("control: feeding paused (%s) until a caretaker re-enables it\n", why);
}

// Set when STOP cut a servo portion short, so the stop alert can say "inspect the feeder".
static bool portionCut = false;

// "Meal skipped" + "scheduled 08:00 meal · <detail>" for the feed node's alert.
// The meal number stays in NVS and the serial log only; the caretaker doesn't need it.
static void mealAlert(const char* kind, const char* severity, const char* what,
                      const char* source, const char* detail) {
  char title[72];
  snprintf(title, sizeof(title), "Meal %s", what);
  raiseAlert(FEED_NODE_ID, kind, severity, title, "%s meal · %s", source, detail);
}

// One meal: checks -> record in NVS -> exactly one portion -> record the end.
// Any failed check skips the meal and pauses. It is never retried or made up later.
// `source`: "scheduled 08:00" or "console", for the log and the alert.
static void runMeal(const char* source) {
  Serial.printf("control: %s meal\n", source);
  EventBits_t state = xEventGroupGetBits(events);
  if (state & ST_MAINTENANCE) {
    mealRecordSkipped("maintenance mode");
    mealAlert("meal_skipped", "warn", "skipped", source, "maintenance mode (firmware update): feeding is halted");
    return;
  }
  if (state & ST_FEED_PAUSED) {
    mealRecordSkipped("feeding is paused");
    char why[64], d[120];
    loadPaused(why, sizeof(why));
    snprintf(d, sizeof(d), "feeding is paused (%s): a caretaker must check and re-enable it", why);
    mealAlert("meal_skipped", "warn", "skipped", source, d);
    return;
  }

  char failed[200];
  if (!mealChecksPass(failed, sizeof(failed))) {
    if (xEventGroupGetBits(events) & CMD_STOP) return;  // the loop's stop handling pauses + alerts
    mealRecordSkipped("a meal check failed");
    pauseFeeding("meal skipped: a check failed");
    mealAlert("meal_skipped", "critical", "skipped, auto-feeding paused", source, failed);
    return;
  }
  // The AI check can take seconds: re-check what may have changed meanwhile.
  state = xEventGroupGetBits(events);
  if (state & (CMD_STOP | ST_MAINTENANCE | ST_FEED_PAUSED)) {
    Serial.println("control: meal abandoned: stop / maintenance / pause during the checks");
    return;
  }

  uint32_t id = mealRecordStart();  // BEFORE the servo moves
  if (!id) {
    pauseFeeding("could not write the meal record to NVS");
    raiseAlert(FEED_NODE_ID, "meal_error", "critical", "Meal not served: flash write failed",
               "%s meal · the meal record could not be saved before feeding, so the servo did not move. "
               "Auto-feeding paused: inspect the gateway", source);
    return;
  }
  bool finished = feedOnePortion();
  mealRecordEnd(id, finished);
  if (finished) {
    // Title only: a record proves just that the servo was commanded (no load cell), and the
    // dashboard says so. An empty detail sends a Discord embed with no description.
    raiseAlert(FEED_NODE_ID, "meal_done", "info", "Meal served", "%s", "");
  } else {
    portionCut = true;  // the loop's stop handling pauses and sends one alert for both
  }
}

// Console "check": the same checks a meal runs, but never feeds, skips, pauses or alerts.
// For testing the AI link and the profile without touching the servo.
static void runCheckOnly() {
  Serial.println("control: dry run (no feeding)");
  char failed[200];
  mealChecksPass(failed, sizeof(failed));
}

// Called every time control wakes (at least once a second): starts a meal at its time,
// or reports one the gateway could not run in time. Each meal time is handled once.
static void checkSchedule() {
  uint32_t now = unixNow();
  if (!now) return;  // no clock yet: nothing is due
  uint32_t slot;
  char label[6];
  SlotDue due = scheduleCheck(now, &slot, label, sizeof(label));
  if (due == SlotDue::NONE) return;
  scheduleHandled(slot);  // FIRST: a reboot during the meal must not run it a second time
  char source[24];
  snprintf(source, sizeof(source), "scheduled %s", label);
  if (due == SlotDue::DUE) {
    runMeal(source);
  } else {
    mealRecordSkipped("missed its time");
    char d[120];
    snprintf(d, sizeof(d), "the gateway was off or had no clock at %s (%lu min late); it is not made up later",
             label, (unsigned long)((now - slot) / 60));
    mealAlert("meal_missed", "warn", "missed", source, d);
  }
}

// Console "feed": one portion by hand, to tune the PLACEHOLDER angles and times.
// Skips the meal checks on purpose (a person is watching), but never in maintenance mode.
static void runTestPortion() {
  if (xEventGroupGetBits(events) & ST_MAINTENANCE) {
    Serial.println("control: test portion refused: maintenance mode");
    return;
  }
  Serial.println("control: TEST portion (manual, no meal checks, not a meal)");
  if (!feedOnePortion()) portionCut = true;  // the loop's stop handling pauses feeding next
}

// STOP (BOOT button or console): servo off, feeding paused, one alert. Button bounce
// can set CMD_STOP again a moment later: that repeat pauses again but doesn't re-alert.
constexpr uint32_t STOP_ALERT_GAP_MS = 3000;

static void handleStop() {
  static uint32_t lastAlertMs = 0;
  static bool     alerted     = false;
  stopServo();
  pauseFeeding("stop requested");
  if (alerted && millis() - lastAlertMs < STOP_ALERT_GAP_MS && !portionCut) return;
  alerted     = true;
  lastAlertMs = millis();
  if (portionCut) {
    raiseAlert(FEED_NODE_ID, "stop", "critical", "STOP during feeding: inspect the feeder",
               "the servo was stopped part-way through a portion. Auto-feeding paused; "
               "check the hopper, then re-enable feeding");
  } else {
    raiseAlert(0, "stop", "warn", "Stop pressed: auto-feeding paused",
               "manual stop (BOOT button or console). A caretaker must re-enable feeding");
  }
  portionCut = false;
}

void controlTask(void*) {
  // After a reboot: a meal cut off mid-portion, or a pause nobody lifted, stays in force.
  uint32_t cut = mealBootCheck();
  scheduleLoad();
  char why[64];
  if (loadPaused(why, sizeof(why))) {
    xEventGroupSetBits(events, ST_FEED_PAUSED);
    Serial.printf("control: feeding still paused from before the reboot (%s): \"resume\" to re-enable\n", why);
    if (cut) {
      raiseAlert(FEED_NODE_ID, "meal_interrupted", "critical", "Meal cut off by a power loss",
                 "the gateway restarted while the servo was moving. Auto-feeding paused; inspect the feeder");
    } else {
      raiseAlert(0, "gateway_restart", "info", "Gateway restarted, feeding still paused",
                 "paused before the restart: %s", why);
    }
  }
  Serial.printf("control: ready, fish profile %s\n", currentFish().name);
  schedulePrint();
  for (;;) {
    // Wait for ANY command bit (pdFALSE = any, not all). Wake at least once a second
    // anyway, to see whether a scheduled meal is due.
    EventBits_t got = xEventGroupWaitBits(events, CMD_MASK, pdFALSE, pdFALSE,
                                          pdMS_TO_TICKS(1000)) & CMD_MASK;
    if (got) xEventGroupClearBits(events, got);  // handled below, exactly once

    if (got & CMD_STOP) {  // safety first: handled before anything else
      handleStop();
      got &= ~(CMD_MEAL | CMD_TEST_FEED);  // a stop cancels anything asked in the same moment
    }
    if (got & CMD_RESUME) {
      if (xEventGroupGetBits(events) & ST_FEED_PAUSED) {
        xEventGroupClearBits(events, ST_FEED_PAUSED);
        savePaused(false, "");
        Serial.println("control: auto-feeding re-enabled by caretaker");
        raiseAlert(0, "resume", "info", "Auto-feeding re-enabled",
                   "a caretaker re-enabled feeding after checking the tank");
      } else {
        Serial.println("control: feeding was not paused");
      }
    }
    if (got & CMD_SCHED) {
      char text[SCHED_TEXT_LEN] = "";
      xQueueReceive(schedBox, text, 0);
      text[SCHED_TEXT_LEN - 1] = '\0';
      scheduleCommand(text);
    }
    if (got & CMD_CHECK) runCheckOnly();
    if (got & CMD_MEAL) runMeal("console");
    if (got & CMD_TEST_FEED) runTestPortion();
    // After the commands: a STOP in the same moment has already paused feeding.
    if (!(xEventGroupGetBits(events) & CMD_STOP)) checkSchedule();
  }
}
