/*
 * ============================================================
 *  FUMEGUARD AI — NODE A  (Sensor Node)
 *  Reads MQ-135 + MQ-2, sends via ESP-NOW to Node C.
 *  Camera is now FULLY INDEPENDENT — no TX/RX wiring needed.
 * ============================================================
 *
 *  WIRING
 *  ──────────────────────────────────────────────────────────
 *  MQ-135 AOUT → [10kΩ] → GPIO34 → [20kΩ] → GND  (voltage divider)
 *  MQ-2   AOUT → [10kΩ] → GPIO35 → [20kΩ] → GND
 *  MQ sensors VCC → 5V,  GND → GND
 *
 *  Status LED: GPIO2 (onboard)
 *
 *  ✅ NO WIRING TO ESP32-CAM — it operates independently
 *
 *  BOARD: "ESP32 Dev Module"
 * ============================================================
 */

#include <esp_now.h>
#include <WiFi.h>
#include <esp_wifi.h>

// ── Pins ─────────────────────────────────────────────────────
#define PIN_MQ135   34
#define PIN_MQ2     35
#define PIN_LED     2

// ── Thresholds (tune after 5-min warm-up in clean air) ───────
#define MQ135_THRESHOLD  400
#define MQ2_THRESHOLD    400

// ── Timing ───────────────────────────────────────────────────
#define SEND_INTERVAL_MS  1000

// ── Node C MAC — Required for Unicast ACKs (Channel Hopping) ──
// Use the MAC address from Node C's startup logs.
uint8_t macNodeC[] = {0x28, 0x05, 0xA5, 0x33, 0x6E, 0xB4};

// ── Packet struct — must be IDENTICAL in NodeC_Main.ino ──────
typedef struct __attribute__((packed)) {
  char  node[2];
  int   mq135;
  int   mq2;
  float mq135_ppm;
  float mq2_ppm;
  bool  gasAlert;
  long  uptime_s;
} SensorPacket;

SensorPacket pkt;
long lastSend = 0;

// ── Simple Rs-based PPM estimate ─────────────────────────────
float rawToPPM(int raw, float scaleFactor) {
  float v = (raw / 4095.0f) * 3.3f;
  if (v < 0.05f) return 0.0f;
  float rs = ((3.3f - v) / v) * 10.0f;
  float r0 = 10.0f; // approximate R0 in clean air — calibrate this
  return scaleFactor * pow(rs / r0, -1.5f); // power curve, PPM rises with gas
}

void onSent(const uint8_t *mac, esp_now_send_status_t s) {
  if (s != ESP_NOW_SEND_SUCCESS) {
    Serial.println("[ESPNOW] !! FAILED to send to Node C");
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_LED, OUTPUT);
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  Serial.print("[A] MAC: "); Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("[A] ESP-NOW INIT FAILED — rebooting");
    delay(1000); ESP.restart();
  }
  
  // MATCH THIS CHANNEL TO YOUR ROUTER'S WiFi CHANNEL (Check Node C logs)
  esp_wifi_set_channel(6, WIFI_SECOND_CHAN_NONE); 
  
  esp_now_register_send_cb(onSent);

  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, macNodeC, 6);
  peer.channel = 0;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK)
    Serial.println("[A] !! Failed to add Node C peer");

  strncpy(pkt.node, "A", 2);
  Serial.println("[A] Ready. Sending sensor data every 2s to Node C...");
}

void loop() {
  long now = millis();

  if (now - lastSend >= SEND_INTERVAL_MS) {
    lastSend = now;

    int r135  = analogRead(PIN_MQ135);
    int r2    = analogRead(PIN_MQ2);
    bool alert = (r135 > MQ135_THRESHOLD) || (r2 > MQ2_THRESHOLD);

    pkt.mq135      = r135;
    pkt.mq2        = r2;
    pkt.mq135_ppm  = rawToPPM(r135, 1.2f);
    pkt.mq2_ppm    = rawToPPM(r2,   0.9f);
    pkt.gasAlert   = alert;
    pkt.uptime_s   = now / 1000;

    esp_now_send(macNodeC, (uint8_t *)&pkt, sizeof(pkt));

    Serial.printf("[A] MQ135=%d(%.1fppm)  MQ2=%d(%.1fppm)  Alert=%s\n",
                  r135, pkt.mq135_ppm, r2, pkt.mq2_ppm,
                  alert ? "YES!" : "no");

    digitalWrite(PIN_LED, !digitalRead(PIN_LED));
  }
}
