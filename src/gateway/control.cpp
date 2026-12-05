// Control task: the only code allowed to start a meal or move the servo. It sleeps on the event group and wakes the moment a command bit is set, from the
// stop button's ISR (E2), the OTA code (E6), the meal schedule or the serial console.
#include "gateway.h"
#include "pins.h"

// ---------------------------------------------------------------- Stop button (E2)
// Interrupt on the falling edge (button pressed). The ISR does the bare minimum: set
// CMD_STOP and return. The real work (stop servo, pause feeding, print) happens later in
// controlTask, which is blocked on the event group and wakes up because of this bit.
// xEventGroupSetBitsFromISR() is the ISR-safe version: it hands the bit-setting to the
// FreeRTOS timer task, and `woken` says whether a higher-priority task is now ready, so
// portYIELD_FROM_ISR switches to it immediately instead of at the next tick.
// Bounce (one press = several edges) is harmless: setting CMD_STOP twice changes nothing.
static void IRAM_ATTR onStopButton() {
  BaseType_t woken = pdFALSE;
  xEventGroupSetBitsFromISR(events, CMD_STOP, &woken);
  portYIELD_FROM_ISR(woken);
}

void stopButtonSetup() {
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
constexpr int      SERVO_REST_DEG  = 0;    // PLACEHOLDER: hopper closed
constexpr int      SERVO_DUMP_DEG  = 90;   // PLACEHOLDER: hopper open, one portion falls
constexpr uint32_t SERVO_HOLD_MS   = 800;  // PLACEHOLDER: time held open
constexpr uint32_t SERVO_RETURN_MS = 600;  // PLACEHOLDER: time to get back before signal off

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
static void pauseFeeding(const char* why) {
  xEventGroupSetBits(events, ST_FEED_PAUSED);
  savePaused(true, why);
  Serial.printf("control: feeding paused (%s) until a caretaker re-enables it\n", why);
  // TODO Discord: notify the caretaker here (alerts table, see CLAUDE.md / memory plan).
}

// One scheduled meal: checks -> record in NVS -> exactly one portion -> record the end.
// Any failed check skips the meal and pauses. It is never retried or made up later.
static void runMeal() {
  EventBits_t state = xEventGroupGetBits(events);
  if (state & ST_MAINTENANCE) { mealRecordSkipped("maintenance mode"); return; }
  if (state & ST_FEED_PAUSED) { mealRecordSkipped("feeding is paused"); return; }

  if (!mealChecksPass()) {
    if (xEventGroupGetBits(events) & CMD_STOP) return;  // the loop's stop handling pauses
    mealRecordSkipped("a meal check failed");
    pauseFeeding("meal skipped: a check failed");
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
    return;
  }
  bool finished = feedOnePortion();
  mealRecordEnd(id, finished);
  // Interrupted: the loop's stop handling pauses feeding (STOP is the only thing that cuts it).
}

// Console "check": the same checks a meal runs, but never feeds, skips or pauses.
// For testing the AI link and the profile without touching the servo.
static void runCheckOnly() {
  Serial.println("control: dry run (no feeding)");
  mealChecksPass();
}

// Console "feed": one portion by hand, to tune the PLACEHOLDER angles and times.
// Skips the meal checks on purpose (a person is watching), but never in maintenance mode.
static void runTestPortion() {
  if (xEventGroupGetBits(events) & ST_MAINTENANCE) {
    Serial.println("control: test portion refused: maintenance mode");
    return;
  }
  Serial.println("control: TEST portion (manual, no meal checks, not a meal)");
  feedOnePortion();  // if STOP cut it short, the loop's stop handling pauses feeding next
}

void controlTask(void*) {
  // After a reboot: a meal cut off mid-portion, or a pause nobody lifted, stays in force.
  mealBootCheck();
  char why[64];
  if (loadPaused(why, sizeof(why))) {
    xEventGroupSetBits(events, ST_FEED_PAUSED);
    Serial.printf("control: feeding still paused from before the reboot (%s): \"resume\" to re-enable\n", why);
  }
  Serial.printf("control: ready, fish profile %s\n", currentFish().name);
  for (;;) {
    // Wait for ANY command bit (pdFALSE = any, not all). Wake at least once a second:
    // the meal schedule, servo timeout and AI result age will be checked here later.
    EventBits_t got = xEventGroupWaitBits(events, CMD_MASK, pdFALSE, pdFALSE,
                                          pdMS_TO_TICKS(1000)) & CMD_MASK;
    if (got) xEventGroupClearBits(events, got);  // handled below, exactly once

    if (got & CMD_STOP) {  // safety first: handled before anything else
      stopServo();
      pauseFeeding("stop requested");
      got &= ~(CMD_MEAL | CMD_TEST_FEED);  // a stop cancels anything asked in the same moment
    }
    if (got & CMD_RESUME) {
      xEventGroupClearBits(events, ST_FEED_PAUSED);
      savePaused(false, "");
      Serial.println("control: auto-feeding re-enabled by caretaker");
    }
    if (got & CMD_CHECK) runCheckOnly();
    if (got & CMD_MEAL) runMeal();
    if (got & CMD_TEST_FEED) runTestPortion();
  }
}
