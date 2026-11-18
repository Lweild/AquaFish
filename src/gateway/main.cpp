// AquaFish GATEWAY
// Receives SensorPacket from nodes, reads its own sensors (turbidity, load cell, water level),
// controls the servo feeder, runs AI, uploads to Supabase, sends notifications.
#include <Arduino.h>
#include "pins.h"
#include "message.h"

// ---- Duplicate filter (E4) ----
// A node re-sends a packet when the gateway's ACK gets lost, so the same packet
// can arrive more than once. Remember the newest packet seen from each node.
// node_id is used directly as the index, so valid ids are 0 .. MAX_NODES-1.
constexpr uint8_t MAX_NODES = 8;

struct NodeState {
  bool     seen     = false;  // false until the first packet from this node
  uint32_t boot_id  = 0;      // boot_id of the newest packet accepted
  uint32_t last_seq = 0;      // seq of the newest packet accepted
};
NodeState nodes[MAX_NODES];

// Returns true if the packet is new and should be processed (and records it),
// false if it is a duplicate or comes from a node_id we cannot track.
// The caller ACKs the packet either way, so the node stops retrying.
bool acceptPacket(const SensorPacket& p) {
  // TODO(human)
  return true;
}

void setup() {
  Serial.begin(115200);
  // TODO: init turbidity ADC, HX711, water level, servo
  // Skip turbidity readings while the servo moves: its current spikes shift the ADC.
  // TODO: init link from nodes (UART or ESP-NOW), WiFi, Supabase
}

void loop() {
  // TODO: receive packets -> read own sensors -> decide/control -> upload
  delay(100);
}
