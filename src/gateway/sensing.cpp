// Sensing task: reads the gateway's own sensors once a second and publishes the newest
// values in gwBox, a length-1 queue used as a mailbox: xQueueOverwrite() replaces the
// old value, readers xQueuePeek() it without taking it away. Nobody ever waits on it.
#include "gateway.h"
#include "pins.h"
#include "adc_util.h"
#include "water_level.h"

constexpr uint32_t SENSE_PERIOD_MS = 1000;
constexpr uint32_t PRINT_EVERY     = 2;  // print a line every 2 reads (2 s) while watching

// Turbidity is read here, not on the node (see CLAUDE.md). Set false if it isn't wired:
// a floating ADC pin uploads noise that looks like a real trend.
constexpr bool READ_TURBIDITY = true;

// Console "watch" toggles the live print. Written by the console, read here: one bool,
// so a plain volatile flag is enough (no half-written value is possible).
volatile bool watchSensors = true;

static float readTurbidityVolts() {
  if (!READ_TURBIDITY) return NAN;
  return readSensorVolts(PIN_TURBIDITY, DIVIDER_RATIO, 20);
}

static void printSensors(const GatewaySensors& gs) {
  Serial.printf("sense: turbidity %.3f V | water %.3f V -> %s\n", gs.turbidity_v, gs.water_v,
                gs.water_ok == 1 ? "below danger line" :
                gs.water_ok == 0 ? "REACHED danger line" : "unknown");
}

void sensingTask(void*) {
  waterLevelSetup();
  GatewaySensors gs;
  bool reached = false;   // last decision, so updateWaterReached() can use it
  uint32_t reads = 0;
  TickType_t lastWake = xTaskGetTickCount();
  for (;;) {
    // The servo's current dips the 5 V rail and shifts ADC readings, so skip a round
    // while it moves. Readers see the reading's age grow and treat it as missing.
    if (!(xEventGroupGetBits(events) & ST_SERVO_MOVING)) {
      gs.turbidity_v = readTurbidityVolts();
      gs.water_v     = readWaterVolts();
      reached        = updateWaterReached(gs.water_v, reached);
      int8_t before  = gs.water_ok;
      gs.water_ok    = reached ? 0 : 1;   // water_ok = still below the danger line
      gs.atMs        = millis();
      // Alert on changes only (updateWaterReached has hysteresis, so no flapping). The first
      // reading after boot (before = -1) alerts only if the water is already too high.
      if (gs.water_ok != before && (before >= 0 || gs.water_ok == 0)) {
        if (gs.water_ok == 0)
          raiseAlert(0, "water_level", "critical", "Water reached the danger line",
                     "the turbidity sensor's top part may get wet: lower the water level (strip %.2f V)",
                     gs.water_v);
        else
          raiseAlert(0, "water_level", "info", "Water back below the danger line",
                     "the turbidity sensor's top part is clear again (strip %.2f V)", gs.water_v);
      }
      xQueueOverwrite(gwBox, &gs);
      if (watchSensors && ++reads % PRINT_EVERY == 0) printSensors(gs);
    }
    // DelayUntil, not Delay: wakes every SENSE_PERIOD_MS however long the reads took.
    xTaskDelayUntil(&lastWake, pdMS_TO_TICKS(SENSE_PERIOD_MS));
  }
}
