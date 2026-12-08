// Instructor ESP-NOW sender, shared by the serial bridge and embedded inference.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

// ---------------- CONFIG ----------------
#define WIFI_CHANNEL 1 // MUST match the wrist board
#define USE_BROADCAST 1 // 1 = no MAC needed (simplest). 0 = send only to WRIST_MAC.
// Only used when USE_BROADCAST is 0. Get it from the wrist board's serial output at boot.
static uint8_t WRIST_MAC[6] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
// ----------------------------------------

struct __attribute__((packed)) Packet { uint8_t magic; uint8_t cmd; uint8_t seq; }; // keep in sync with wrist
static const uint8_t MAGIC = 0xA5;
static const uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static constexpr unsigned kBroadcastRepeatMs = 15;

static uint8_t seqNum;
static const uint8_t *target;

#ifdef AST_EMBEDDED_INFERENCE
bool beginEmbeddedUsb();
void pollEmbeddedUsb();
static bool embeddedReady;
#endif

static bool sendWristPacket(char c, uint8_t seq) {
Packet p = {MAGIC, (uint8_t)(c - '0'), seq};
return esp_now_send(target, (uint8_t *)&p, sizeof(p)) == ESP_OK;
}

#ifdef AST_EMBEDDED_INFERENCE
unsigned wristRepeatDelayMs() {
return USE_BROADCAST ? kBroadcastRepeatMs : 0;
}

bool sendWristCommand(char c, bool repeat) {
if (!repeat) ++seqNum;
return sendWristPacket(c, seqNum);
}
#else
bool sendWristCommand(char c) {
const bool accepted = sendWristPacket(c, ++seqNum);
#if USE_BROADCAST
// Broadcast has no ACK/retry, so send twice; the wrist drops the duplicate by seq.
delay(kBroadcastRepeatMs);
sendWristPacket(c, seqNum);
#endif
return accepted;
}
#endif

void setup() {
#ifdef AST_EMBEDDED_INFERENCE
if (!beginEmbeddedUsb()) return;
#else
Serial.begin(115200);
delay(3000); // time for the Serial Monitor to connect
#endif

WiFi.mode(WIFI_STA);
WiFi.disconnect();
esp_wifi_set_channel(WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE); // same channel on both boards

if (esp_now_init() != ESP_OK) {
Serial.println("ERROR: ESP-NOW init failed");
return;
}
target = USE_BROADCAST ? BROADCAST_MAC : WRIST_MAC;

esp_now_peer_info_t peer = {};
memcpy(peer.peer_addr, target, 6);
peer.channel = WIFI_CHANNEL;
peer.encrypt = false;
if (esp_now_add_peer(&peer) != ESP_OK) {
Serial.println("ERROR: add peer failed");
#ifdef AST_EMBEDDED_INFERENCE
return;
#endif
}

seqNum = (uint8_t)esp_random();
#ifdef AST_EMBEDDED_INFERENCE
embeddedReady = true;
#else
Serial.printf("Instructor ready (%s). Send 1=left 2=right 3=stop 4=start\n",
USE_BROADCAST ? "broadcast" : "unicast");
#endif
}

void loop() {
#ifdef AST_EMBEDDED_INFERENCE
if (embeddedReady) pollEmbeddedUsb();
else delay(1);
#else
while (Serial.available()) {
char c = Serial.read();
if (c < '1' || c > '4') continue; // ignore newlines and junk

Serial.printf("cmd %c %s\n", c, sendWristCommand(c) ? "sent" : "SEND ERROR");
}
#endif
}
