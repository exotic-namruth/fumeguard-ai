/*
 * ============================================================
 *  FUMEGUARD AI — NODE C  (Bridge + Fan Controller)
 *  - Receives sensor data via ESP-NOW from Node A
 *  - Subscribes to fumeguard/camera for person detection from ESP32-CAM
 *  - Controls 12V fan via IRLZ44N MOSFET
 *  - Publishes everything to dashboard via MQTT
 *
 *  CAMERA IS NOW FULLY INDEPENDENT:
 *  ✅ No TX/RX wires to camera
 *  ✅ Camera publishes motion to MQTT, Node C reads from there
 * ============================================================
 *
 *  WIRING
 *  ──────────────────────────────────────────────────────────
 *  Fan control:
 *    GPIO25 → 100Ω → IRLZ44N GATE
 *    IRLZ44N DRAIN → Fan -ve terminal
 *    Fan +ve → 12V supply +ve
 *    12V supply -ve → IRLZ44N SOURCE → shared GND
 *    1N4007 flyback diode: CATHODE→12V rail, ANODE→DRAIN
 *
 *  Status LEDs:
 *    GPIO2  → Green LED → 330Ω → GND  (heartbeat)
 *    GPIO4  → Red LED   → 330Ω → GND  (alert/fan on)
 *
 *  BOARD: "ESP32 Dev Module"
 *
 *  LIBRARIES:
 *    - PubSubClient by Nick O'Leary
 *    - ArduinoJson by Benoit Blanchon
 *
 *  MQTT TOPICS:
 *    SUBSCRIBES:
 *      fumeguard/camera    ← person detection from ESP32-CAM
 *      fumeguard/commands  ← manual fan override from dashboard
 *    PUBLISHES:
 *      fumeguard/sensors   → full sensor + fan + person JSON
 *      fumeguard/fan       → "ON" / "OFF"
 *      fumeguard/alert     → "PURGING", "EVACUATE_FIRST", "ALL_CLEAR"
 *      fumeguard/status    → heartbeat every 5s
 * ============================================================
 */

#include <esp_now.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

// ── Sensor packet — must match NodeA_Main.ino EXACTLY ─────────
typedef struct __attribute__((packed)) {
  char  node[2];
  int   mq135;
  int   mq2;
  float mq135_ppm;
  float mq2_ppm;
  bool  gasAlert;
  long  uptime_s;
} SensorPacket;

Preferences preferences;
bool shouldSaveConfig = false;

void saveConfigCallback() {
  shouldSaveConfig = true;
}

// ── WiFi + MQTT ───────────────────────────────────────────────
char mqtt_broker[40] = "10.160.204.242";  // Dynamically updated via WiFiManager
const int   MQTT_PORT   = 1883;
const char* MQTT_CLIENT = "fumeguard_nodeC";

// ── Topics ────────────────────────────────────────────────────
#define TOPIC_SENSORS   "fumeguard/sensors"
#define TOPIC_FAN       "fumeguard/fan"
#define TOPIC_ALERT     "fumeguard/alert"
#define TOPIC_STATUS    "fumeguard/status"
#define TOPIC_CMD       "fumeguard/commands"
#define TOPIC_CAMERA    "fumeguard/camera"    // ← receives from ESP32-CAM

// ── Pins ─────────────────────────────────────────────────────
#define PIN_FAN_MOSFET  25
#define PIN_LED_GREEN   2
#define PIN_LED_RED     4

// ── Timing + logic ────────────────────────────────────────────
#define EVACUATE_WAIT_MS   30000   // wait 30s if person present before fan
#define AUTO_CLEAR_MS      15000   // fan stays on 15s after gas clears
#define HEARTBEAT_MS        5000
#define MQTT_RETRY_MS       5000   // gap between broker connection attempts
#define CAMERA_TIMEOUT_MS  10000   // if no camera message for 10s, assume offline

SensorPacket latest;
bool newData = false;

// ── Camera state (received from MQTT) ─────────────────────────
bool cameraMotion   = false;
bool cameraOnline   = false;
long lastCameraMsg  = 0;
String cameraIP     = "—";

// ── Fan state machine ─────────────────────────────────────────
enum FanState { FAN_OFF, FAN_PENDING_EVACUATE, FAN_ON, FAN_COOLDOWN };
FanState fanState    = FAN_OFF;
long fanStateTime    = 0;
bool fanPhysicalOn   = false;

// ── Manual/AI Override State ───────────────────────────────────
bool manualOverride = false;
long overrideTime = 0;
#define OVERRIDE_TIMEOUT_MS 60000 // 1 minute timeout for overrides

WiFiClient   wifiClient;
PubSubClient mqtt(wifiClient);

// ── ESP-NOW receive callback ──────────────────────────────────
void onReceive(const uint8_t *mac, const uint8_t *data, int len) {
  if (len == sizeof(SensorPacket)) {
    memcpy(&latest, data, sizeof(SensorPacket));
    newData = true;
    Serial.printf("[ESP-NOW] From Node %s: MQ135=%d  MQ2=%d  Alert=%s\n",
                  latest.node, latest.mq135, latest.mq2,
                  latest.gasAlert ? "YES!" : "no");
  }
}

// ── Fan helpers ───────────────────────────────────────────────
void setFan(bool on) {
  if (fanPhysicalOn == on) return;
  fanPhysicalOn = on;
  digitalWrite(PIN_FAN_MOSFET, on ? HIGH : LOW);
  digitalWrite(PIN_LED_RED, on ? HIGH : LOW);
  Serial.printf("[FAN] %s\n", on ? "ON 💨" : "OFF");
  mqtt.publish(TOPIC_FAN, on ? "ON" : "OFF", true);
}

void publishAlert(const char* msg) {
  mqtt.publish(TOPIC_ALERT, msg, true);
  Serial.printf("[ALERT] %s\n", msg);
}

// ── Fan state machine logic ───────────────────────────────────
void updateFanLogic(bool gasAlert, bool motion) {
  long now = millis();

  if (manualOverride) {
    if (now - overrideTime > OVERRIDE_TIMEOUT_MS) {
      manualOverride = false; // Expire override after 1 minute
      Serial.println("[C] Override expired. Reverting to normal logic.");
    } else {
      return; // Skip automatic logic while overridden
    }
  }

  switch (fanState) {
    case FAN_OFF:
      if (gasAlert) {
        if (motion) {
          fanState = FAN_PENDING_EVACUATE;
          fanStateTime = now;
          publishAlert("EVACUATE_FIRST");
          Serial.println("[LOGIC] Human present — 30s evacuation window before fan");
        } else {
          fanState = FAN_ON;
          fanStateTime = now;
          setFan(true);
          publishAlert("PURGING");
        }
      }
      break;

    case FAN_PENDING_EVACUATE:
      if (!gasAlert) {
        fanState = FAN_OFF;
        publishAlert("ALL_CLEAR");
      } else if (now - fanStateTime >= EVACUATE_WAIT_MS) {
        fanState = FAN_ON;
        fanStateTime = now;
        setFan(true);
        publishAlert("PURGING");
        Serial.println("[LOGIC] Evacuation timeout — fan activated regardless");
      }
      break;

    case FAN_ON:
      if (!gasAlert) {
        fanState = FAN_COOLDOWN;
        fanStateTime = now;
        publishAlert("GAS_CLEARING");
      }
      break;

    case FAN_COOLDOWN:
      if (gasAlert) {
        fanState = FAN_ON;
        publishAlert("PURGING");
      } else if (now - fanStateTime >= AUTO_CLEAR_MS) {
        fanState = FAN_OFF;
        setFan(false);
        publishAlert("ALL_CLEAR");
      }
      break;
  }
}

// ── Publish sensor + camera data together ────────────────────
void publishSensors(const SensorPacket &p) {
  StaticJsonDocument<320> doc;
  doc["node"]       = p.node;
  doc["mq135"]      = p.mq135;
  doc["mq2"]        = p.mq2;
  doc["mq135_ppm"]  = serialized(String(p.mq135_ppm, 1));
  doc["mq2_ppm"]    = serialized(String(p.mq2_ppm, 1));
  doc["gasAlert"]   = p.gasAlert;
  doc["motion"]     = cameraMotion;          // ← from Camera MQTT topic
  doc["cameraOnline"] = cameraOnline;
  doc["cameraIP"]   = cameraIP;
  doc["uptime"]     = p.uptime_s;
  doc["fan"]        = fanPhysicalOn ? "ON" : "OFF";

  char buf[320];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_SENSORS, buf);
}

// ── MQTT callback — handles both commands and camera data ─────
void onMqttMessage(char *topic, byte *payload, unsigned int len) {
  String msg = "";
  for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];

  // ── Camera topic — person detection from ESP32-CAM ──────────
  if (String(topic) == TOPIC_CAMERA) {
    lastCameraMsg = millis();
    cameraOnline = true;

    StaticJsonDocument<256> doc;
    DeserializationError err = deserializeJson(doc, msg);
    if (!err) {
      cameraMotion = doc["motion"] | false;
      if (doc.containsKey("ip")) cameraIP = doc["ip"].as<String>();
      Serial.printf("[CAM-MQTT] motion=%s ip=%s\n",
                    cameraMotion ? "PERSON" : "clear",
                    cameraIP.c_str());
    }
    return;
  }

  // ── Manual fan override from dashboard ──────────────────────
  if (String(topic) == TOPIC_CMD) {
    Serial.printf("[MQTT CMD] %s: %s\n", topic, msg.c_str());
    if (msg == "FAN_ON")  { 
      setFan(true);  
      fanState = FAN_ON; 
      manualOverride = true;
      overrideTime = millis();
      Serial.println("[C] Manual/AI Override: Fan ON");
    }
    if (msg == "FAN_OFF") { 
      setFan(false); 
      fanState = FAN_OFF; 
      manualOverride = false; // Release override
      Serial.println("[C] Manual Override: Fan OFF");
    }
  }
}

// Makes at most one attempt per call. Fan logic runs in the same loop, so a
// missing broker must not hold it up with a retry loop.
void reconnectMQTT() {
  static bool attempted = false;
  static unsigned long lastAttemptEnd = 0;

  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  if (attempted && millis() - lastAttemptEnd < MQTT_RETRY_MS) return;

  Serial.print("[MQTT] Connecting...");
  if (mqtt.connect(MQTT_CLIENT)) {
    Serial.println(" connected!");
    mqtt.subscribe(TOPIC_CMD);
    mqtt.subscribe(TOPIC_CAMERA);  // ← listen for camera data
    Serial.println("[MQTT] Subscribed to fumeguard/commands + fumeguard/camera");
  } else {
    Serial.printf(" failed (rc=%d) — next try in %ds\n", mqtt.state(), MQTT_RETRY_MS / 1000);
  }
  attempted = true;
  lastAttemptEnd = millis();
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_FAN_MOSFET, OUTPUT); digitalWrite(PIN_FAN_MOSFET, LOW);
  pinMode(PIN_LED_GREEN,  OUTPUT); digitalWrite(PIN_LED_GREEN, LOW);
  pinMode(PIN_LED_RED,    OUTPUT); digitalWrite(PIN_LED_RED, LOW);

  preferences.begin("fumeguard", false);
  String saved_mqtt = preferences.getString("mqtt_ip", "10.160.204.242");
  strncpy(mqtt_broker, saved_mqtt.c_str(), sizeof(mqtt_broker));

  WiFi.mode(WIFI_AP_STA);  // AP_STA: STA mode for WiFi, ESP-NOW on STA interface
  Serial.print("[C] MAC: "); Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("[C] ESP-NOW FAILED — reboot");
    delay(1000); ESP.restart();
  }
  esp_now_register_recv_cb(onReceive);

  WiFiManager wm;
  wm.setSaveConfigCallback(saveConfigCallback);
  
  WiFiManagerParameter custom_mqtt_server("server", "MQTT Broker IP (Laptop)", mqtt_broker, 40);
  wm.addParameter(&custom_mqtt_server);

  wm.setConfigPortalTimeout(180); // 3 minutes timeout so ESP-NOW still works without WiFi

  if (!wm.autoConnect("FumeGuard_NodeC")) {
    Serial.println("[WiFi] Failed to connect and hit timeout");
    Serial.println("[WiFi] FAILED — ESP-NOW still works, MQTT won't");
  } else {
    Serial.print("\n[WiFi] ✅ IP: "); Serial.println(WiFi.localIP());
  }

  if (shouldSaveConfig) {
    preferences.putString("mqtt_ip", custom_mqtt_server.getValue());
    strncpy(mqtt_broker, custom_mqtt_server.getValue(), sizeof(mqtt_broker));
  }

  mqtt.setServer(mqtt_broker, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  mqtt.setBufferSize(512);
  mqtt.setSocketTimeout(2);  // seconds; default 15 would stall fan control
  
  if (WiFi.status() == WL_CONNECTED) {
    reconnectMQTT();
  }

  Serial.println("[C] Node C ready. ESP-NOW + MQTT bridge running.");
}

long lastHeartbeat = 0;

void loop() {
  if (!mqtt.connected()) reconnectMQTT();
  mqtt.loop();

  // Check camera timeout — mark offline if no message in 10s
  if (cameraOnline && (millis() - lastCameraMsg > CAMERA_TIMEOUT_MS)) {
    cameraOnline = false;
    cameraMotion = false; // safe default if camera dies
    Serial.println("[CAM] ⚠ Camera offline (no MQTT message for 10s)");
  }

  // Process new sensor packet from Node A
  if (newData) {
    newData = false;
    updateFanLogic(latest.gasAlert, cameraMotion); // use camera motion
    if (mqtt.connected()) publishSensors(latest);
  }

  // Heartbeat every 5s
  long now = millis();
  if (now - lastHeartbeat >= HEARTBEAT_MS) {
    lastHeartbeat = now;
    digitalWrite(PIN_LED_GREEN, !digitalRead(PIN_LED_GREEN));

    if (mqtt.connected()) {
      StaticJsonDocument<192> doc;
      doc["node"]        = "C";
      doc["fan"]         = fanPhysicalOn ? "ON" : "OFF";
      doc["uptime"]      = now / 1000;
      doc["wifi_rssi"]   = WiFi.RSSI();
      doc["cameraOnline"]= cameraOnline;
      doc["cameraMotion"]= cameraMotion;
      char buf[192];
      serializeJson(doc, buf);
      mqtt.publish(TOPIC_STATUS, buf);
    }
  }
}
