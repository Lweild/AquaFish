// Ingest task: node packets in, Readings out.
// The ESP-NOW receive callback runs inside the WiFi driver's task (core 0). An HTTPS
// upload there would stall the radio for seconds, so it only checks the size and copies
// the frame into rxQueue. This task does the rest: duplicate filter, attach the gateway's
// own turbidity, hand the row to the network task, feed the on-board AI (ai.cpp).
// It never blocks on the network.
#include "gateway.h"
#include <atomic>
#include <esp_now.h>

// Counters written by the radio callback and this task, read by this task's report.
static std::atomic<uint32_t> rxBadSize{0};      // wrong length or version: another device, or old firmware
static std::atomic<uint32_t> rxQueueFull{0};    // this task fell behind
static std::atomic<uint32_t> uploadQueueFull{0}; // the network task fell behind (long WiFi outage)

// ---------------------------------------------------------------- Node link (ESP-NOW)
static void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(SensorPacket) || data[0] != MSG_VERSION) { rxBadSize++; return; }
  RxItem item;
  memcpy(&item.packet, data, sizeof(SensorPacket));
  memcpy(item.mac, info->src_addr, 6);
  item.rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  item.rxMs = millis();
  if (xQueueSend(rxQueue, &item, 0) != pdTRUE) rxQueueFull++;  // never block the WiFi task
}

bool startEspNow() {
  if (esp_now_init() != ESP_OK) return false;
  return esp_now_register_recv_cb(onReceive) == ESP_OK;
}

// ---------------------------------------------------------------- Duplicate filter (E4)
// A node re-sends a packet when the gateway's ACK gets lost, so the same packet
// can arrive more than once. Remember the newest packet seen from each node.
// node_id is used directly as the index, so valid ids are 0 .. MAX_NODES-1 (gateway.h).

struct NodeState {
  bool     seen     = false;  // false until the first packet from this node
  uint32_t boot_id  = 0;      // boot_id of the newest packet accepted
  uint32_t last_seq = 0;      // seq of the newest packet accepted
};
static NodeState nodes[MAX_NODES];

// True if this packet was already accepted earlier (a re-send), so it must not become a
// second row. Only looks, never changes nodes[]: rememberPacket() does that, and only
// once the packet is safely queued. p.node_id is already known to be < MAX_NODES.
static bool isDuplicate(const SensorPacket& p) {
  const NodeState& n = nodes[p.node_id];
  if (!n.seen) return false;                 // first packet ever from this node
  if (p.boot_id != n.boot_id) return false;  // node rebooted: new boot_id, seq restarts at 0
  // Same boot: the node only moves to seq+1 after an ACK or giving up, so an equal or
  // lower seq can only be a re-send or a late copy of a packet we already uploaded.
  return p.seq <= n.last_seq;
}

static void rememberPacket(const SensorPacket& p) {
  NodeState& n = nodes[p.node_id];
  n.seen     = true;
  n.boot_id  = p.boot_id;
  n.last_seq = p.seq;
}

// ---------------------------------------------------------------- ACK back to the node (E4)
static std::atomic<uint32_t> ackSendFail{0};

// Replies to the MAC the packet came from, so it works whether the node unicasts or
// broadcasts. ESP-NOW can only send to a registered peer: add each node on first contact
// (the driver holds up to 20). Channel 0 = the channel the radio is on, i.e. the hotspot's.
static void sendAck(const RxItem& item) {
  static const uint8_t NO_MAC[6] = {0};
  if (memcmp(item.mac, NO_MAC, 6) == 0) return;  // simulated node: nobody to answer
  if (!esp_now_is_peer_exist(item.mac)) {
    esp_now_peer_info_t peer{};
    memcpy(peer.peer_addr, item.mac, 6);
    peer.channel = 0;
    peer.ifidx   = WIFI_IF_STA;
    peer.encrypt = false;
    if (esp_now_add_peer(&peer) != ESP_OK) { ackSendFail++; return; }
  }
  AckPacket ack{MSG_VERSION, item.packet.node_id, item.packet.boot_id, item.packet.seq};
  if (esp_now_send(item.mac, (const uint8_t*)&ack, sizeof(ack)) != ESP_OK) ackSendFail++;
}

// ---------------------------------------------------------------- Simulated nodes
// Scalability demo: extra nodes generated on the gateway itself, pushed through the SAME
// queue as real packets, so every row still goes through isDuplicate() and the upload path.
// 0 = off. With 2, rows for node2 and node3 appear next to the real node1.
constexpr uint8_t  SIMULATED_NODES = 0;
constexpr uint32_t SIM_PERIOD_MS   = 5000;

static float wobble(float centre, float spread) {
  return centre + spread * ((float)random(-1000, 1001) / 1000.0f);
}

static void injectSimulatedPackets() {
  static uint32_t lastMs = 0, simSeq = 0;
  if (SIMULATED_NODES == 0 || (lastMs != 0 && millis() - lastMs < SIM_PERIOD_MS)) return;
  lastMs = millis();
  for (uint8_t i = 0; i < SIMULATED_NODES; i++) {
    RxItem item{};
    item.packet.version = MSG_VERSION;
    item.packet.node_id = 2 + i;
    item.packet.boot_id = gatewayBootId;  // the gateway's own boot counter
    item.packet.seq     = simSeq;
    item.packet.temp_c  = wobble(26.0f, 0.5f);
    item.packet.ph      = wobble(7.0f, 0.2f);
    item.packet.tds_ppm = wobble(180.0f, 10.0f);
    item.rxMs           = millis();
    if (xQueueSend(rxQueue, &item, 0) != pdTRUE) rxQueueFull++;
  }
  simSeq++;
}

// ---------------------------------------------------------------- Packet -> Reading
// The gateway's newest sensor values, or "unknown" (NAN / -1) if sensing hasn't produced
// any recently (sensor not wired, or reads paused while the servo moves).
constexpr uint32_t GW_SENSOR_MAX_AGE_MS = 5000;

static GatewaySensors latestGatewaySensors() {
  GatewaySensors gs;
  if (xQueuePeek(gwBox, &gs, 0) != pdTRUE || millis() - gs.atMs > GW_SENSOR_MAX_AGE_MS) {
    return GatewaySensors{};  // defaults: turbidity NAN, water_ok -1
  }
  return gs;
}

// The ACK means "the gateway has it now". So: duplicate -> ACK again (the node missed the
// first one); new and queued -> remember + ACK; queue full -> NO ACK and not remembered,
// so the node's re-send is treated as new and gets another chance.
static void handlePacket(const RxItem& item) {
  const SensorPacket& p = item.packet;
  char who[56];
  describePacket(who, sizeof(who), p, item.rssi);
  if (p.node_id >= MAX_NODES) {  // can't track it, so can't filter it: don't ACK either
    Serial.printf("%s -> node_id out of range (max %u), dropped\n", who, MAX_NODES - 1);
    return;
  }
  if (isDuplicate(p)) {
    Serial.printf("%s -> duplicate, dropped, ACKed again\n", who);
    sendAck(item);
    return;
  }
  // The meal check judges the feed node's newest packet, even if the upload queue is full.
  if (p.node_id == FEED_NODE_ID) {
    NodeLatest latest{p, item.rxMs};
    xQueueOverwrite(nodeBox, &latest);
  }
  GatewaySensors gs = latestGatewaySensors();
  Reading r;
  r.packet      = p;
  r.turbidity_v = gs.turbidity_v;
  r.water_ok    = gs.water_ok;
  r.rssi        = item.rssi;
  r.rxMs        = item.rxMs;
  r.measuredUnix = unixNow();  // 0 until NTP synced; network fills it in from rxMs later
  // 0 timeout: if the network task is stuck in a reconnect, don't wait for it here.
  if (xQueueSend(uploadQueue, &r, 0) != pdTRUE) { uploadQueueFull++; return; }
  rememberPacket(p);
  sendAck(item);
  // After the ACK, so the node is never kept waiting. Accepted rows only, so a re-sent
  // packet is never counted twice. When this reading starts a new minute, the finished
  // one is scored here (a few ms once a minute, see ai.cpp).
  aiAddReading(r);
}

static void reportCounters() {
  static uint32_t bad = 0, rxFull = 0, upFull = 0, ackFail = 0;
  if (rxBadSize == bad && rxQueueFull == rxFull && uploadQueueFull == upFull &&
      ackSendFail == ackFail) return;
  bad = rxBadSize; rxFull = rxQueueFull; upFull = uploadQueueFull; ackFail = ackSendFail;
  Serial.printf("ingest: %lu bad packets, %lu dropped (rx queue full), %lu not ACKed "
                "(upload queue full), %lu ACK send errors\n", (unsigned long)bad,
                (unsigned long)rxFull, (unsigned long)upFull, (unsigned long)ackFail);
}

void ingestTask(void*) {
  RxItem item;
  for (;;) {
    // Sleep until a packet arrives; wake at least every 500 ms for the simulated nodes.
    if (xQueueReceive(rxQueue, &item, pdMS_TO_TICKS(500)) == pdTRUE) {
      handlePacket(item);
    }
    injectSimulatedPackets();
    reportCounters();
  }
}
