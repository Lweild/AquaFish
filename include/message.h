// Packets between a sensor node and the gateway.
// Shared by both programs, so the format always matches on both sides.
#pragma once
#include <stdint.h>

// v4: added AckPacket (E4). Flash node and gateway together: a mismatch is dropped silently.
constexpr uint8_t MSG_VERSION = 4;

struct __attribute__((packed)) SensorPacket {
  uint8_t  version;     // = MSG_VERSION
  uint8_t  node_id;     // which sensor node sent this (scalability)
  uint32_t boot_id;     // random per power-up: seq restarts at 0 after a reboot,
                        // so (boot_id, seq) is what makes a packet unique.
                        // Must stay <= 0x7FFFFFFF: readings.boot_id is a signed Postgres integer.
  uint32_t seq;         // packet counter, for ack/retry and loss stats
  float    temp_c;      // DS18B20
  float    ph;          // pH probe
  float    tds_ppm;     // TDS/EC
  // Field names match the Supabase columns in public.readings.
  // node_id is sent as a number here; the gateway turns it into the text "node<id>".
  // Read on the gateway itself, so NOT in this packet: turbidity_v, water_ok.
};

// Gateway -> node, E4: "I have this packet, stop re-sending it". Sent only after the
// gateway queued the packet for upload (or already had it: a duplicate is ACKed again,
// because a re-send means the node never got the first ACK). Different size from
// SensorPacket, so each side tells them apart by length.
struct __attribute__((packed)) AckPacket {
  uint8_t  version;     // = MSG_VERSION
  uint8_t  node_id;     // copied from the packet being ACKed
  uint32_t boot_id;     // copied: an ACK for an older boot must not count
  uint32_t seq;         // copied
};
