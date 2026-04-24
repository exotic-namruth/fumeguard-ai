# Wiring Reference — FumeGuard AI

## Node A — Sensor ESP32

```
ESP32 Dev Module
│
├── GPIO34 ◄── MQ-135 voltage divider output
│              MQ-135 AOUT ──[10kΩ]── GPIO34 ──[20kΩ]── GND
│              MQ-135 VCC → 5V
│              MQ-135 GND → GND
│
├── GPIO35 ◄── MQ-2 voltage divider output
│              MQ-2 AOUT ──[10kΩ]── GPIO35 ──[20kΩ]── GND
│              MQ-2 VCC → 5V
│              MQ-2 GND → GND
│
├── GPIO2  ──► LED (heartbeat, blinks every packet)
│              GPIO2 ──[330Ω]── LED(+) | LED(-) ── GND
│
└── (WiFi only, no wiring to Node C or Camera)
```

## Node C — Bridge ESP32

```
ESP32 Dev Module
│
├── GPIO25 ──► [100Ω] ──► IRLZ44N GATE
│              IRLZ44N DRAIN ──► Fan (−)
│              Fan (+) ──► 12V supply (+)
│              12V supply (−) ──► IRLZ44N SOURCE ──► GND
│
│              Flyback diode (1N4007):
│              CATHODE ──► 12V supply (+)
│              ANODE   ──► IRLZ44N DRAIN
│
├── GPIO2  ──► Green LED (heartbeat)
│              GPIO2 ──[330Ω]── LED(+) | LED(-) ── GND
│
└── GPIO4  ──► Red LED (alert / fan active)
               GPIO4 ──[330Ω]── LED(+) | LED(-) ── GND
```

## ESP32-CAM — AI Thinker Module

```
No external sensor wiring.
Camera module is self-contained on the AI Thinker board.

FTDI Flashing wiring (only needed during firmware upload):
  FTDI GND  → CAM GND
  FTDI TX   → CAM GPIO3 (marked RX on board)
  FTDI RX   → CAM GPIO1 (marked TX on board)
  FTDI 3.3V → CAM 3.3V  (or use separate 5V on CAM 5V pin)
  GPIO0     → GND        ← flash mode. Remove after upload, press RST.

Runtime: only power required (5V via VCC/GND or USB adapter).
```

## Voltage Divider — Why It's Mandatory

MQ sensors output 0–5V on their analog pin.
ESP32 ADC absolute maximum is 3.3V — exceeding this destroys the GPIO.

The 10kΩ + 20kΩ voltage divider scales the output:

  Vout = Vin × R2 / (R1 + R2)
       = 5V  × 20kΩ / (10kΩ + 20kΩ)
       = 5V  × 0.667
       = 3.33V  ✓ safe

## Power Budget

| Component | Supply | Current |
|---|---|---|
| ESP32 (Node A) | 5V USB | ~240mA peak |
| ESP32 (Node C) | 5V USB | ~240mA peak |
| ESP32-CAM | 5V (separate recommended) | ~310mA peak |
| 12V Fan | 12V supply | ~200–500mA |
| MQ-135 | 5V | ~150mA (heater) |
| MQ-2 | 5V | ~150mA (heater) |

Keep the 12V fan supply separate from the ESP32 USB supplies.
All GNDs must share a common reference point.
