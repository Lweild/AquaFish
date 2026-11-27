// Packet sent from a sensor node to the gateway.
// Shared by both programs, so the format always matches on both sides.
#pragma once
#include <stdint.h>

constexpr uint8_t MSG_VERSION = 3;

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
  // Read on the gateway itself, so NOT in this packet: turbidity_v, water_ok, food_g.
};
