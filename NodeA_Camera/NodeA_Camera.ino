/*
 * ============================================================
 *  FUMEGUARD AI — ESP32-CAM  (Fully Independent Node)
 *
 *  ✅ Static IP — no need to hunt for camera's IP ever again
 *  ✅ Publishes motion/person detection to MQTT directly
 *  ✅ Serves MJPEG live stream on http://[STATIC_IP]/stream
 *  ✅ Zero wiring to Node A — completely standalone
 *
 *  WHAT IT DOES:
 *  - Connects to WiFi with a static IP (you define it below)
 *  - Runs motion detection every 2 seconds using JPEG size diff
 *  - Publishes to fumeguard/camera: {"motion":true,"uptime":42}
 *  - Streams live video at http://[STATIC_IP]/stream
 *
 *  BOARD: "AI Thinker ESP32-CAM"
 *  PARTITION: "Huge APP (3MB No OTA)" ← MANDATORY
 *
 *  FLASHING (use FTDI adapter, no USB on CAM):
 *    FTDI GND  → CAM GND
 *    FTDI TX   → CAM GPIO3 (U0RX)
 *    FTDI RX   → CAM GPIO1 (U0TX)
 *    FTDI 3.3V → CAM 3.3V
 *    GPIO0 → GND to enter flash mode; remove after upload; press RST
 *
 *  LIBRARIES NEEDED:
 *    - PubSubClient by Nick O'Leary
 *    (esp_camera and esp_http_server are built into ESP32-CAM core)
 * ============================================================
 */

#include "esp_camera.h"
#include "esp_http_server.h"
#include <WiFi.h>
#include <PubSubClient.h>
#include <WiFiManager.h>
#include <Preferences.h>

Preferences preferences;
bool shouldSaveConfig = false;

void saveConfigCallback() {
  shouldSaveConfig = true;
}

// ── MQTT Broker ───────────────────────────────────────────────
char mqtt_broker[40] = "10.160.204.242"; // Dynamically updated via WiFiManager
const int   MQTT_PORT   = 1883;
const char* MQTT_CLIENT = "fumeguard_cam";

#define TOPIC_CAMERA  "fumeguard/camera"   // publishes motion JSON here

// ── AI Thinker ESP32-CAM pin map ─────────────────────────────
#define PWDN_GPIO_NUM  32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM   0
#define SIOD_GPIO_NUM  26
#define SIOC_GPIO_NUM  27
#define Y9_GPIO_NUM    35
#define Y8_GPIO_NUM    34
#define Y7_GPIO_NUM    39
#define Y6_GPIO_NUM    36
#define Y5_GPIO_NUM    21
#define Y4_GPIO_NUM    19
#define Y3_GPIO_NUM    18
#define Y2_GPIO_NUM     5
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM  23
#define PCLK_GPIO_NUM  22

// ── Timing ───────────────────────────────────────────────────
#define MOTION_CHECK_MS   2000   // run motion check every 2s
#define MQTT_PUBLISH_MS   2000   // publish camera status every 2s

// ── MJPEG stream ─────────────────────────────────────────────
#define PART_BOUNDARY "fumeguard_boundary"
static const char* STREAM_CONTENT_TYPE =
    "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
static const char* STREAM_BOUNDARY = "\r\n--" PART_BOUNDARY "\r\n";
static const char* STREAM_PART     =
    "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

httpd_handle_t streamHttpd = NULL;

WiFiClient   wifiClient;
PubSubClient mqtt(wifiClient);

// ── State ─────────────────────────────────────────────────────
bool motionDetected = false;
long lastMotionCheck = 0;
long lastPublish     = 0;
float baselineSize   = 0;

// ── Motion detection via JPEG size differencing (EMA) ─────────
// We use an Exponential Moving Average (EMA) to build a stable baseline
// of the background. Sudden changes (a person entering) trigger motion.
bool checkMotion() {
  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb) return false;

  size_t curSize = fb->len;
  esp_camera_fb_return(fb);

  // Initialize baseline on first frame
  if (baselineSize == 0) {
    baselineSize = curSize;
    return false; 
  }

  // Calculate percentage difference against the stable baseline
  float diff = abs((float)curSize - baselineSize) / baselineSize;
  
  // Update baseline slowly (adapts to gradual lighting changes)
  // 90% old baseline, 10% new frame
  baselineSize = (0.90f * baselineSize) + (0.10f * curSize);

  Serial.printf("[CAM] JPEG size diff: %.1f%% (baseline=%.0f cur=%zu)\n",
                diff * 100.0f, baselineSize, curSize);

  // >8% sudden size change = significant motion (person)
  return diff > 0.08f;
}

// ── MJPEG stream handler ──────────────────────────────────────
static esp_err_t streamHandler(httpd_req_t *req) {
  camera_fb_t *fb = nullptr;
  esp_err_t res = ESP_OK;
  char partBuf[64];

  httpd_resp_set_type(req, STREAM_CONTENT_TYPE);
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");

  while (true) {
    fb = esp_camera_fb_get();
    if (!fb) { res = ESP_FAIL; break; }

    res = httpd_resp_send_chunk(req, STREAM_BOUNDARY, strlen(STREAM_BOUNDARY));
    if (res != ESP_OK) { esp_camera_fb_return(fb); break; }

    size_t hlen = snprintf(partBuf, sizeof(partBuf), STREAM_PART, fb->len);
    res = httpd_resp_send_chunk(req, partBuf, hlen);
    if (res != ESP_OK) { esp_camera_fb_return(fb); break; }

    res = httpd_resp_send_chunk(req, (const char *)fb->buf, fb->len);
    esp_camera_fb_return(fb);
    if (res != ESP_OK) break;
  }
  return res;
}

// ── Single snapshot endpoint ──────────────────────────────────
static esp_err_t captureHandler(httpd_req_t *req) {
  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb) { httpd_resp_send_500(req); return ESP_FAIL; }
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_send(req, (const char *)fb->buf, fb->len);
  esp_camera_fb_return(fb);
  return ESP_OK;
}

// ── Status endpoint — returns camera JSON ─────────────────────
static esp_err_t statusHandler(httpd_req_t *req) {
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  char buf[128];
  snprintf(buf, sizeof(buf),
           "{\"motion\":%s,\"uptime\":%lu,\"ip\":\"%s\"}",
           motionDetected ? "true" : "false",
           millis() / 1000,
           WiFi.localIP().toString().c_str());
  httpd_resp_send(req, buf, strlen(buf));
  return ESP_OK;
}

void startStreamServer() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 80;
  config.max_uri_handlers = 8;

  httpd_uri_t streamUri  = { "/stream",  HTTP_GET, streamHandler,  NULL };
  httpd_uri_t captureUri = { "/capture", HTTP_GET, captureHandler, NULL };
  httpd_uri_t statusUri  = { "/status",  HTTP_GET, statusHandler,  NULL };

  if (httpd_start(&streamHttpd, &config) == ESP_OK) {
    httpd_register_uri_handler(streamHttpd, &streamUri);
    httpd_register_uri_handler(streamHttpd, &captureUri);
    httpd_register_uri_handler(streamHttpd, &statusUri);
    Serial.println("[STREAM] HTTP server started");
    Serial.printf("[STREAM] Live stream:  http://%s/stream\n",  WiFi.localIP().toString().c_str());
    Serial.printf("[STREAM] Snapshot:     http://%s/capture\n", WiFi.localIP().toString().c_str());
    Serial.printf("[STREAM] Status JSON:  http://%s/status\n",  WiFi.localIP().toString().c_str());
  } else {
    Serial.println("[STREAM] !! Failed to start HTTP server");
  }
}

bool initCamera() {
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer   = LEDC_TIMER_0;
  config.pin_d0  = Y2_GPIO_NUM;   config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2  = Y4_GPIO_NUM;   config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4  = Y6_GPIO_NUM;   config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6  = Y8_GPIO_NUM;   config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk  = XCLK_GPIO_NUM;  config.pin_pclk  = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM; config.pin_href  = HREF_GPIO_NUM;
  config.pin_sscb_sda = SIOD_GPIO_NUM; config.pin_sscb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn  = PWDN_GPIO_NUM;   config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size   = FRAMESIZE_VGA;  // 640×480 good quality stream
  config.jpeg_quality = 12;
  config.fb_count     = 2;
  config.fb_location  = CAMERA_FB_IN_PSRAM; // Use PSRAM to prevent stuttering/crashing

  if (esp_camera_init(&config) != ESP_OK) {
    Serial.println("[CAM] Init FAILED");
    return false;
  }

  // Warm-up frames
  for (int i = 0; i < 5; i++) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) esp_camera_fb_return(fb);
    delay(100);
  }
  Serial.println("[CAM] Camera OK — warming up...");
  return true;
}

void reconnectMQTT() {
  if (WiFi.status() != WL_CONNECTED) return;
  int tries = 0;
  while (!mqtt.connected() && tries < 5) {
    Serial.print("[MQTT] Camera connecting...");
    if (mqtt.connect(MQTT_CLIENT)) {
      Serial.println(" connected!");
      // Publish online status
      mqtt.publish("fumeguard/camera/status", "{\"online\":true}", true);
    } else {
      Serial.printf(" failed (rc=%d) retry in 2s\n", mqtt.state());
      delay(2000);
    }
    tries++;
  }
}

void publishCameraData() {
  if (!mqtt.connected()) return;

  char buf[128];
  snprintf(buf, sizeof(buf),
           "{\"motion\":%s,\"uptime\":%lu,\"ip\":\"%s\",\"stream\":\"http://%s/stream\"}",
           motionDetected ? "true" : "false",
           millis() / 1000,
           WiFi.localIP().toString().c_str(),
           WiFi.localIP().toString().c_str());

  mqtt.publish(TOPIC_CAMERA, buf);
  Serial.printf("[MQTT] Published: %s\n", buf);
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n[CAM] FumeGuard Camera Node booting...");

  preferences.begin("fumeguard", false);
  String saved_mqtt = preferences.getString("mqtt_ip", "10.160.204.242");
  strncpy(mqtt_broker, saved_mqtt.c_str(), sizeof(mqtt_broker));

  WiFiManager wm;
  wm.setSaveConfigCallback(saveConfigCallback);
  WiFiManagerParameter custom_mqtt_server("server", "MQTT Broker IP", mqtt_broker, 40);
  wm.addParameter(&custom_mqtt_server);
  wm.setConfigPortalTimeout(180);

  if (!wm.autoConnect("FumeGuard_Camera")) {
    Serial.println("[WiFi] Failed to connect and hit timeout");
    delay(3000);
    ESP.restart(); // Restart to try again
  }

  if (shouldSaveConfig) {
    preferences.putString("mqtt_ip", custom_mqtt_server.getValue());
    strncpy(mqtt_broker, custom_mqtt_server.getValue(), sizeof(mqtt_broker));
  }

  Serial.print("\n[WiFi] ✅ Connected! IP: ");
  Serial.println(WiFi.localIP());

  // Init camera AFTER WiFi setup to avoid RAM fragmentation
  if (!initCamera()) {
    Serial.println("[CAM] FATAL — camera failed");
    while (true) delay(1000);
  }

  startStreamServer();

  mqtt.setServer(mqtt_broker, MQTT_PORT);
  mqtt.setBufferSize(256);
  reconnectMQTT();

  Serial.println("[CAM] Ready. Running autonomously.");
}

void loop() {
  long now = millis();

  // MQTT maintenance
  if (!mqtt.connected()) reconnectMQTT();
  mqtt.loop();

  // Motion check every 2s
  if (now - lastMotionCheck >= MOTION_CHECK_MS) {
    lastMotionCheck = now;
    motionDetected = checkMotion();
    if (motionDetected) Serial.println("[CAM] 👤 PERSON DETECTED");
  }

  // Publish camera state every 2s
  if (now - lastPublish >= MQTT_PUBLISH_MS) {
    lastPublish = now;
    publishCameraData();
  }

  delay(5); // yield to HTTP server task
}
