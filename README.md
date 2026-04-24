# 🛡️ FumeGuard AI — Proactive Air Quality Intelligence

<div align="center">

![FumeGuard AI Banner](docs/images/banner.png)

**PROBLEM 6 — ProtoForge AI 2026 | The Idea Lab Hardware Hackathon**  
**Institution:** REVA University &nbsp;|&nbsp; **Team:** NIRVANA

[![Arduino](https://img.shields.io/badge/Arduino-ESP32-00979D?logo=arduino&logoColor=white)](https://www.arduino.cc/)
[![MQTT](https://img.shields.io/badge/MQTT-Mosquitto-660066?logo=eclipse-mosquitto&logoColor=white)](https://mosquitto.org/)
[![License](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Hackathon](https://img.shields.io/badge/ProtoForge_AI-2026-c8f135)](https://protoforge-ai-2026-reva.web.app)

> *"FumeGuard AI doesn't just detect toxic gas — it locates the leak source on a room map, predicts when danger arrives, and activates ventilation **before** humans are at risk."*

</div>

---

## 🧠 What Makes This Different

Every other gas detection system is **purely reactive** — a single sensor hits a threshold, an alarm sounds. Too late.

FumeGuard AI is a **Distributed Toxic Intelligence Network (DTIN)** that does three things no single-sensor system can:

| Capability | How |
|---|---|
| **Spatial awareness** | 2 sensor nodes triangulate gas origin on a room map |
| **Human presence detection** | ESP32-CAM runs frame-differencing motion detection on-device |
| **Proactive ventilation** | Linear regression forecasts toxic levels 30 seconds ahead and activates fans *before* the threshold is crossed |

If a human is detected in the room during a gas event, the system gives a **30-second evacuation window** before forcing the fan on. If the lab is empty, the fan activates immediately. That branching logic is what separates DTIN from every other team's project.

---

## 🏗️ System Architecture

```
┌─────────────────────────────────────────────────────────────────┐
│                    Lab Entrance Zone                            │
│                                                                 │
│  ┌─────────────┐    ESP-NOW     ┌─────────────────────────────┐ │
│  │  NODE A     │ ────────────► │  NODE C (Bridge)            │ │
│  │  ESP32      │               │  ESP32                      │ │
│  │  MQ-135     │               │  IRLZ44N + 12V Fan          │ │
│  │  MQ-2       │               │  WiFi → Mosquitto MQTT      │ │
│  └─────────────┘               └─────────────────────────────┘ │
│                                          │                      │
│  ┌─────────────┐    WiFi/MQTT            │ MQTT                 │
│  │  ESP32-CAM  │ ─────────────────────► │                      │
│  │  Static IP  │                         ▼                      │
│  │  MJPEG stream                  ┌─────────────┐              │
│  │  Motion det.│               ┌─►│  Mosquitto  │◄──┐          │
│  └─────────────┘               │  │  (Laptop)   │   │          │
│                                 │  └─────────────┘   │          │
│                                 │         │           │          │
│                          Node C │         │ WebSocket │          │
│                                 │         ▼           │          │
│                                 │  ┌─────────────┐   │          │
│                                 └──│  Dashboard  │───┘          │
│                                    │  (Browser)  │              │
│                                    └─────────────┘              │
└─────────────────────────────────────────────────────────────────┘
```

### Three-Layer Intelligence Stack

**Edge Layer** — Node A reads MQ-135 + MQ-2 sensors every second and broadcasts via ESP-NOW. The ESP32-CAM independently runs JPEG frame-differencing motion detection and publishes to MQTT.

**Bridge Layer** — Node C is the only node that needs internet. It receives ESP-NOW from Node A, reads camera motion from MQTT, runs the fan state machine, and forwards everything to Mosquitto.

**Intelligence Layer** — The React-compatible dashboard runs a linear regression forecast over the last 10 readings, projects 30 seconds ahead, and proactively commands the fan via MQTT before the danger threshold is crossed.

---

## 📁 Repository Structure

```
fumeguard-ai/
├── NodeA_Main/
│   └── NodeA_Main.ino        # Sensor ESP32 — MQ-135, MQ-2, ESP-NOW TX
├── NodeA_Camera/
│   └── NodeA_Camera.ino      # ESP32-CAM — MJPEG stream + motion detection
├── NodeC_Main/
│   └── NodeC_Main.ino        # Bridge ESP32 — fan control + MQTT publisher
├── dashboard.html             # Single-file dashboard (open in any browser)
├── mosquitto.conf             # Mosquitto broker config (MQTT + WebSocket)
├── docs/
│   └── wiring/               # Circuit diagrams
└── README.md
```

---

## 🔧 Hardware

### Bill of Materials

| Component | Qty | Role |
|---|---|---|
| ESP32 DevKit v1 (38-pin) | 2 | Node A (sensor) + Node C (bridge) |
| AI Thinker ESP32-CAM | 1 | Motion detection + live stream |
| MQ-135 Gas Sensor | 1 | Air quality / CO₂ / VOC detection |
| MQ-2 Gas Sensor | 1 | Flammable gas / smoke detection |
| IRLZ44N MOSFET | 1 | Fan switching (logic-level, 3.3V gate) |
| 1N4007 Flyback Diode | 1 | Back-EMF protection |
| 12V DC Exhaust Fan | 1 | Zone ventilation |
| 10kΩ Resistors | 2 | Voltage divider (top half) |
| 20kΩ Resistors | 2 | Voltage divider (bottom half) |
| 100Ω Resistor | 1 | MOSFET gate resistor |
| 330Ω Resistors | 2 | Status LEDs |
| FTDI USB-Serial adapter | 1 | ESP32-CAM flashing |

**Total cost: ~₹835 in additional components** (within ₹1,000–2,000 cap)

### Critical Wiring Rules

**1. Voltage divider is MANDATORY for MQ sensors.**  
MQ sensors output 0–5V. ESP32 ADC maximum is 3.3V. Without the divider, the GPIO is destroyed.
```
Sensor AOUT ──[10kΩ]── GPIO Pin ──[20kΩ]── GND
Output = 5V × 20k/(10k+20k) = 3.33V ✓
```

**2. ADC1 pins only.**  
ADC2 is disabled during WiFi operation. Use GPIO34, 35, 36 exclusively.

**3. Flyback diode on every fan.**  
Inductive back-EMF kills MOSFETs. Place 1N4007 with CATHODE→12V rail, ANODE→DRAIN.

**4. Maximum operating voltage: 12V DC** — well within the 24V DC safety limit.

### Node A — Sensor ESP32 Wiring
```
MQ-135 AOUT → [10kΩ] → GPIO34 → [20kΩ] → GND
MQ-2   AOUT → [10kΩ] → GPIO35 → [20kΩ] → GND
MQ-135 VCC  → 5V
MQ-2   VCC  → 5V
Status LED  → GPIO2 → [330Ω] → GND
```

### Node C — Bridge ESP32 Wiring
```
GPIO25 → [100Ω] → IRLZ44N GATE
IRLZ44N DRAIN  → Fan (−)
Fan (+)         → 12V supply (+)
12V supply (−)  → IRLZ44N SOURCE → GND (shared)
1N4007: CATHODE → 12V rail, ANODE → DRAIN
Green LED: GPIO2 → [330Ω] → GND (heartbeat)
Red LED:   GPIO4 → [330Ω] → GND (alert/fan on)
```

### ESP32-CAM Flashing Wiring (FTDI)
```
FTDI GND  → CAM GND
FTDI TX   → CAM GPIO3 (U0RX)
FTDI RX   → CAM GPIO1 (U0TX)
FTDI 3.3V → CAM 3.3V
GPIO0     → GND  ← enter flash mode (remove after upload)
```

---

## 🚀 Getting Started

### Prerequisites

**Arduino IDE Libraries** (install via Library Manager):
- `PubSubClient` by Nick O'Leary
- `ArduinoJson` by Benoit Blanchon
- `WiFiManager` by tzapu

**Mosquitto MQTT Broker** (on your laptop):
```bash
# Linux / Mac
sudo apt install mosquitto mosquitto-clients

# Windows — download from https://mosquitto.org/download/
```

### Step 1 — Get Node C's MAC Address

Upload this to Node C's ESP32 first:
```cpp
#include <WiFi.h>
void setup() { Serial.begin(115200); WiFi.mode(WIFI_STA); Serial.println(WiFi.macAddress()); }
void loop() {}
```
Copy the output (e.g. `28:05:A5:33:6E:B4`) — you need it for Node A.

### Step 2 — Flash Node A

Open `NodeA_Main/NodeA_Main.ino`. Paste Node C's MAC:
```cpp
uint8_t macNodeC[] = {0x28, 0x05, 0xA5, 0x33, 0x6E, 0xB4}; // ← your MAC
```
Also set the WiFi channel to match your router (check Node C's serial output after it connects):
```cpp
// After esp_now_init() in setup():
esp_wifi_set_channel(6, WIFI_SECOND_CHAN_NONE); // ← match your router channel
```

Board: `ESP32 Dev Module` | Partition: `Default 4MB`

### Step 3 — Flash ESP32-CAM

Open `NodeA_Camera/NodeA_Camera.ino`.

Board: `AI Thinker ESP32-CAM`  
**Partition: `Huge APP (3MB No OTA)` ← MANDATORY or it won't compile**

Wire FTDI as shown above. Short GPIO0→GND before powering to enter flash mode.

On first boot, the CAM creates a WiFi AP called `FumeGuard_Camera`. Connect to it and enter your WiFi credentials + Mosquitto laptop IP via the portal.

### Step 4 — Flash Node C

Open `NodeC_Main/NodeC_Main.ino`.

Board: `ESP32 Dev Module`

On first boot, Node C creates a WiFi AP called `FumeGuard_NodeC`. Connect and enter your WiFi credentials + Mosquitto laptop IP.

### Step 5 — Start Mosquitto

```bash
mosquitto -c mosquitto.conf -v
```

Find your laptop's IP (this is your MQTT broker address):
```bash
# Linux/Mac
ip addr | grep "inet 192"

# Windows
ipconfig | findstr "IPv4"
```

### Step 6 — Open Dashboard

Open `dashboard.html` in any browser. Enter your Mosquitto IP:
```
ws://192.168.X.X:9001
```
Click Connect — you'll see live sensor data, the camera stream auto-loads, and the AI forecast kicks in after 10 readings.

---

## 🤖 AI & Intelligence Features

### 1. Motion Detection (On-Device, No ML)
The ESP32-CAM computes an **Exponential Moving Average (EMA)** of JPEG frame sizes. When a person enters the frame, the compressed size spikes significantly above the EMA baseline.

```
score = |currentSize - EMA| / EMA
motion = score > 0.08  (8% deviation)
EMA updates: 90% old + 10% new (adapts to gradual lighting changes)
```

### 2. Proactive AI Forecast (Dashboard)
Linear regression over the last 10 sensor readings projects gas levels 30 seconds into the future:

```
slope = (N·ΣXY - ΣX·ΣY) / (N·ΣX² - (ΣX)²)
predicted = current + (slope × 30)
```
If `predicted ≥ DANGER_THRESHOLD` and slope is rising, the dashboard commands `FAN_ON` via MQTT — before the danger level is reached.

### 3. Human-Aware Fan Logic (Node C)
```
GAS detected + MOTION detected  →  30s evacuation window → fan ON
GAS detected + no motion        →  fan ON immediately (auto-purge)
Fan ON + gas clears             →  15s cooldown → fan OFF
Manual override via dashboard   →  60s timeout, then auto-release
```

### 4. MQTT Topics

| Topic | Direction | Payload |
|---|---|---|
| `fumeguard/sensors` | Node C → Dashboard | Full sensor + camera + fan JSON |
| `fumeguard/fan` | Node C → Dashboard | `"ON"` / `"OFF"` (retained) |
| `fumeguard/alert` | Node C → Dashboard | `"PURGING"`, `"EVACUATE_FIRST"`, `"ALL_CLEAR"` |
| `fumeguard/camera` | CAM → Node C | `{"motion":true,"ip":"...","stream":"..."}` |
| `fumeguard/commands` | Dashboard → Node C | `"FAN_ON"` / `"FAN_OFF"` |
| `fumeguard/status` | Node C → Dashboard | Heartbeat JSON every 5s |

---

## 📊 Dashboard Features

- **Live gas chart** — 60-point rolling history with gradient fill
- **AI Forecast panel** — real-time slope analysis with 30s projection
- **Camera stream** — auto-loads from IP received via MQTT, no manual config
- **Incident snapshots** — canvas captures the camera frame on every alert
- **Event log** — timestamped, colour-coded, last 50 events
- **Fan override** — force ON/OFF from dashboard, auto-expires after 60s
- **Node topology map** — visual A → C → Cloud with live status colours
- **Camera rotation** — in case the module is mounted sideways

---

## 🛠️ Troubleshooting

| Symptom | Likely cause | Fix |
|---|---|---|
| ESP-NOW delivery always fails | Channel mismatch | Set Node A's channel to match router's channel |
| MQ sensors read max (4095) | No voltage divider | Add 10kΩ + 20kΩ divider |
| Camera stream won't load | CORS or wrong IP | Verify CAM is on WiFi; IP auto-loads from MQTT |
| Dashboard shows no data | MQTT not connected | Check broker IP and `ws://IP:9001` URL |
| Camera init failed 0x105 | Wrong partition | Select "Huge APP (3MB No OTA)" |
| Fan never activates | Threshold too high | Lower threshold to 400, calibrate in clean air |
| Motion always triggered | Light flickering | Raise EMA threshold from 0.08 to 0.12 |

---

## 👥 Team NIRVANA

| Name | Role |
|---|---|
| **Namruth** | Hardware Lead — circuit design, sensor wiring, MOSFET switching |
| **Prajwal GB** | AI/ML Engineer — motion detection, LSTM forecasting, dashboard AI |

**Institution:** REVA University, Bengaluru  
**Event:** ProtoForge AI 2026 — The Idea Lab Hardware Hackathon  
**Problem:** Problem 6 — FumeGuard AI (Proactive Air Quality & AI Ventilation)

---

## 📄 License

MIT License — see [LICENSE](LICENSE) for details.

---

<div align="center">

*We are not building a prototype. We are building the blueprint for intelligent lab safety.*

**REVA University · AICTE IDEA Lab · ProtoForge AI 2026**

</div>
