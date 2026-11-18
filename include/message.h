// Packet sent from a sensor node to the gateway.
// Shared by both programs, so the format always matches on both sides.
#pragma once
#include <stdint.h>

constexpr uint8_t MSG_VERSION = 3;

struct __attribute__((packed)) SensorPacket {
  uint8_t  version;     // = MSG_VERSION
  uint8_t  node_id;     // which sensor node sent this (scalability)
  uint32_t boot_id;     // random per power-up: seq restarts at 0 after a reboot,
                        // so (boot_id, seq) is what makes a packet unique
  uint32_t seq;         // packet counter, for ack/retry and loss stats
  float    temp_c;      // DS18B20
  float    ph;          // pH probe
  float    tds_ppm;     // TDS/EC
  // Turbidity is read on the gateway itself, so it is not in this packet.
};
