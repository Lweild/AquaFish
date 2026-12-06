// Outbox (E4 store-and-forward): readings the cloud could not take are appended to a file
// in the ESP32's internal flash (LittleFS, on min_spiffs.csv's 128 KB data partition: the app
// slots were enlarged for the on-board AI + OTA), and re-sent oldest first when the cloud is
// back. It survives a reboot.
//
//   /outbox.bin  fixed-size records, appended at the end, never rewritten
//   /outbox.pos  byte offset of the oldest record not yet sent
//
// Sending a row only moves the offset (a 4-byte write); nothing is erased until every
// row has been sent, then both files are deleted. Flash wears out with erases, so it is
// written only while the cloud is unreachable, never during normal operation.
// Only the network task calls push / peek / pop, so no lock is needed. outboxCount() is
// an atomic so the console can read it from another task.
#include "gateway.h"
#include <LittleFS.h>
#include <atomic>

static const char* DATA_PATH = "/outbox.bin";
static const char* POS_PATH  = "/outbox.pos";

// Bump when Reading or this record changes: a file written by older firmware is then
// discarded instead of being read back as garbage.
constexpr uint8_t  OUTBOX_FORMAT    = 1;
// 96 KB of the 128 KB partition (LittleFS needs the rest for its own blocks): ~2,000 rows,
// about 3 hours of cloud outage with one node every 5 s. Was 768 KB (~a day) on the default
// partition table, before the app slots were enlarged for the on-board AI.
constexpr uint32_t OUTBOX_MAX_BYTES = 96 * 1024;

struct OutboxRecord {
  uint8_t  format;   // = OUTBOX_FORMAT
  uint32_t gwBoot;   // gateway boot that stored it: Reading.rxMs only means something then
  Reading  reading;
};

static bool                  mounted = false;
static uint32_t              readPos = 0;   // offset of the oldest unsent record
static std::atomic<uint32_t> pending{0};

uint32_t outboxCount() { return pending; }

static uint32_t dataSize() {
  File f = LittleFS.open(DATA_PATH, "r");
  if (!f) return 0;
  uint32_t n = f.size();
  f.close();
  return n;
}

static void savePos() {
  File f = LittleFS.open(POS_PATH, "w");
  if (f) { f.write((const uint8_t*)&readPos, sizeof(readPos)); f.close(); }
}

// Everything sent (or the files are unusable): start again from empty files.
static void clearOutbox() {
  LittleFS.remove(DATA_PATH);
  LittleFS.remove(POS_PATH);
  readPos = 0;
  pending = 0;
}

bool outboxSetup() {
  // true = format the partition if it can't be mounted (first use, or corrupted).
  mounted = LittleFS.begin(true);
  if (!mounted) { Serial.println("outbox: LittleFS mount failed, no buffering"); return false; }

  uint32_t size = dataSize();
  File p = LittleFS.open(POS_PATH, "r");
  if (p) { if (p.read((uint8_t*)&readPos, sizeof(readPos)) != sizeof(readPos)) readPos = 0; p.close(); }

  // A size that isn't a whole number of records = power lost mid-write, or another format.
  OutboxRecord first;
  File d = LittleFS.open(DATA_PATH, "r");
  bool formatOk = !d || (d.read((uint8_t*)&first, sizeof(first)) == sizeof(first) &&
                         first.format == OUTBOX_FORMAT);
  if (d) d.close();
  if (!formatOk || readPos > size) {
    Serial.println("outbox: old or damaged file, discarded");
    clearOutbox();
    size = 0;
  }
  size -= size % sizeof(OutboxRecord);  // ignore a half-written last record
  pending = (size - readPos) / sizeof(OutboxRecord);
  Serial.printf("outbox: %lu rows waiting from before this boot (%lu KB flash used)\n",
                (unsigned long)pending, (unsigned long)(size / 1024));
  if (pending == 0 && size > 0) clearOutbox();
  return true;
}

bool outboxPush(const Reading& r) {
  if (!mounted) return false;
  if (dataSize() + sizeof(OutboxRecord) > OUTBOX_MAX_BYTES) return false;  // full: drop newest
  OutboxRecord rec{OUTBOX_FORMAT, gatewayBootId, r};
  File f = LittleFS.open(DATA_PATH, "a");
  if (!f) return false;
  bool ok = f.write((const uint8_t*)&rec, sizeof(rec)) == sizeof(rec);
  f.close();
  if (ok) pending++;
  return ok;
}

bool outboxPeek(Reading& r, uint32_t& gwBoot) {
  if (!mounted || pending == 0) return false;
  File f = LittleFS.open(DATA_PATH, "r");
  if (!f) { clearOutbox(); return false; }
  OutboxRecord rec;
  bool ok = f.seek(readPos) && f.read((uint8_t*)&rec, sizeof(rec)) == sizeof(rec) &&
            rec.format == OUTBOX_FORMAT;
  f.close();
  if (!ok) { Serial.println("outbox: unreadable record, outbox cleared"); clearOutbox(); return false; }
  r = rec.reading;
  gwBoot = rec.gwBoot;
  return true;
}

void outboxPop() {
  if (pending == 0) return;
  readPos += sizeof(OutboxRecord);
  pending--;
  if (pending == 0) clearOutbox();  // all sent: free the flash
  else              savePos();      // a reboot now resumes from the next row, not the first
}
