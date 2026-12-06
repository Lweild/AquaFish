// Meal schedule: up to MAX_MEALS local wall-clock times a day, kept in NVS.
// Only controlTask calls these (the console hands its text over through schedBox), so the
// schedule needs no lock. Judged on the NTP clock: before the first sync nothing is due.
//
// Rules (CLAUDE.md "Feeding logic"):
//   - A meal time is handled exactly once: the newest handled time is saved in NVS BEFORE
//     the meal runs, so a crash or reboot during the meal can't run it again.
//   - A time more than SCHED_GRACE_S late (gateway off, no clock) is MISSED: reported to
//     the caretaker, never made up later. Only the newest missed time is reported, so a
//     gateway that was off for a day doesn't fire a burst of alerts (or meals).
#include "gateway.h"
#include <Preferences.h>

constexpr uint8_t  MAX_MEALS     = 4;
constexpr uint32_t SCHED_GRACE_S = 5 * 60;  // a meal may start up to 5 min late
static const char* NVS_SCHED     = "sched";  // keys: n, t (minutes of the day), last

static uint16_t mealMin[MAX_MEALS];  // minutes after local midnight, sorted
static uint8_t  mealCount = 0;
static uint32_t lastSlot  = 0;       // UTC seconds of the newest handled meal time, 0 = none

static void fmtMinutes(uint16_t m, char* out, size_t n) {
  snprintf(out, n, "%02u:%02u", m / 60, m % 60);
}

void scheduleLoad() {
  Preferences p;
  p.begin(NVS_SCHED, true);
  mealCount = p.getUChar("n", 0);
  if (mealCount > MAX_MEALS) mealCount = 0;
  if (mealCount && p.getBytes("t", mealMin, sizeof(mealMin)) != sizeof(mealMin)) mealCount = 0;
  lastSlot = p.getUInt("last", 0);
  p.end();
}

static void scheduleSave() {
  Preferences p;
  p.begin(NVS_SCHED, false);
  p.putUChar("n", mealCount);
  p.putBytes("t", mealMin, sizeof(mealMin));
  p.putUInt("last", lastSlot);
  p.end();
}

void schedulePrint() {
  if (!mealCount) {
    Serial.println("schedule: none (set with e.g. \"sched 08:00 18:00\")");
    return;
  }
  Serial.print("schedule (Thailand time):");
  for (uint8_t i = 0; i < mealCount; i++) {
    char t[6];
    fmtMinutes(mealMin[i], t, sizeof(t));
    Serial.printf(" %s", t);
  }
  Serial.println(unixNow() ? "" : "  (waiting for NTP: nothing runs until the clock is set)");
}

// "HH:MM" -> minutes of the day, -1 if invalid.
static int parseTime(const char* s) {
  int h, m;
  char extra;
  if (sscanf(s, "%d:%d%c", &h, &m, &extra) != 2 || h < 0 || h > 23 || m < 0 || m > 59) return -1;
  return h * 60 + m;
}

void scheduleCommand(const char* text) {
  if (!text[0]) { schedulePrint(); return; }

  uint16_t mins[MAX_MEALS];
  uint8_t  n = 0;
  if (strcmp(text, "off") != 0) {
    char buf[SCHED_TEXT_LEN];
    snprintf(buf, sizeof(buf), "%s", text);
    for (char* tok = strtok(buf, " ,"); tok; tok = strtok(nullptr, " ,")) {
      int m = parseTime(tok);
      if (m < 0) { Serial.printf("schedule: \"%s\" is not a time (use HH:MM, 24 h)\n", tok); return; }
      bool dup = false;
      for (uint8_t i = 0; i < n; i++) dup |= mins[i] == m;
      if (dup) continue;
      if (n == MAX_MEALS) { Serial.printf("schedule: at most %u meals a day\n", MAX_MEALS); return; }
      mins[n++] = (uint16_t)m;
    }
    if (!n) { Serial.println("schedule: no times given"); return; }
    for (uint8_t i = 1; i < n; i++)  // insertion sort, n <= 4
      for (uint8_t j = i; j > 0 && mins[j - 1] > mins[j]; j--) { uint16_t t = mins[j]; mins[j] = mins[j - 1]; mins[j - 1] = t; }
  }
  memset(mealMin, 0, sizeof(mealMin));
  memcpy(mealMin, mins, n * sizeof(uint16_t));
  mealCount = n;
  // Times earlier today are not "missed": the schedule starts now.
  lastSlot = unixNow();
  scheduleSave();
  schedulePrint();
}

SlotDue scheduleCheck(uint32_t nowUnix, uint32_t* slotUnix, char* label, size_t n) {
  if (!mealCount || !nowUnix) return SlotDue::NONE;
  // Work in local seconds, find the newest meal time at or before now (today or yesterday).
  int64_t local    = (int64_t)nowUnix + LOCAL_UTC_OFFSET_S;
  int64_t dayStart = local - local % 86400;
  int64_t newest   = -1;
  uint16_t which   = 0;
  for (uint8_t i = 0; i < mealCount; i++) {
    int64_t s = dayStart + mealMin[i] * 60LL;
    if (s > local) s -= 86400;
    if (s > newest) { newest = s; which = mealMin[i]; }
  }
  uint32_t slot = (uint32_t)(newest - LOCAL_UTC_OFFSET_S);
  if (slot <= lastSlot) return SlotDue::NONE;  // already handled

  *slotUnix = slot;
  fmtMinutes(which, label, n);
  if (nowUnix - slot <= SCHED_GRACE_S) return SlotDue::DUE;
  if (lastSlot == 0) {  // no history at all (first clock after setting it unsynced): don't cry wolf
    scheduleHandled(slot);
    return SlotDue::NONE;
  }
  return SlotDue::MISSED;
}

void scheduleHandled(uint32_t slotUnix) {
  lastSlot = slotUnix;
  Preferences p;
  p.begin(NVS_SCHED, false);
  p.putUInt("last", lastSlot);
  p.end();
}
