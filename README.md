# Smart Home Light Control (ESP32)

An IoT Smart Home lighting controller built on the **ESP32** that lets you control two room lights (**Living Room** and **Bedroom**) from a responsive mobile-friendly web dashboard, adjust LED brightness with **PWM dimming**, set **auto-off countdown timers**, and enable **AUTO (LDR) mode** with hysteresis so lights respond smoothly to ambient room brightness without flickering.

> **Codtech IT Solutions — Internet of Things Internship (Task 1)**  
> **Author:** Shaik Abdul Haris  
> **Repository:** [github.com/shaikabdulharis-code/Smart_Home-Light-Control](https://github.com/shaikabdulharis-code/Smart_Home-Light-Control)

---

## Features

- **Responsive Web Dashboard** — Dark-mode UI served directly from the ESP32 over Wi-Fi (works on phone, tablet, and desktop; zero external CDN dependencies).
- **Individual Room Control** — Toggle **Living Room** (`GPIO 26`) and **Bedroom** (`GPIO 27`) lights independently, plus **All ON / All OFF** master buttons.
- **PWM Brightness Dimming** — Smooth 0–100% brightness sliders (5 kHz, 8-bit LEDC PWM) for LEDs, with a simple `USE_RELAY_MODULE` flag for 2-channel relays (supports active-LOW and active-HIGH boards).
- **Smart AUTO Mode (LDR + Hysteresis)** — Averages 8 ADC samples with exponential smoothing and applies a configurable hysteresis band (`±hysteresis`) to prevent rapid on/off flickering near the threshold.
- **Configurable LDR Polarity** — Supports both Wokwi's `wokwi-photoresistor-sensor` (higher ADC = darker, enabled by default) and standard voltage dividers (lower ADC = darker).
- **Auto-Off Timers** — Schedule 1m, 5m, or 15m auto-off countdowns per light directly from the dashboard.
- **REST JSON API** — Clean HTTP endpoints (`/api/status`, `/api/light`, `/api/auto`, `/api/all`, `/api/timer`, `/api/config`) plus backward-compatible `/toggle?l=1|2|auto`.
- **Activity Log** — Rolling log of the latest 10 events with uptime timestamps.
- **ESP32 Core 2.x & 3.x Compatible** — Automatically selects the matching `ledc` PWM API at compile time.
- **No-Hardware Testing** — Includes a complete Wokwi circuit (`diagram.json` + `wokwi.toml`) **and** a standalone browser + Python simulator (`simulator/`).

---

## System Architecture

```mermaid
flowchart LR
    User["Phone / Laptop Browser"] -- "HTTP Dashboard & REST API" --> ESP["ESP32 DevKit (WebServer :80)"]
    LDR["LDR Photoresistor Module"] -- "Analog Voltage (ADC1)" --> ESP
    ESP -- "PWM / Relay (GPIO 26)" --> L1["Living Room Light"]
    ESP -- "PWM / Relay (GPIO 27)" --> L2["Bedroom Light"]
    ESP -- "Heartbeat (GPIO 2)" --> LED["Onboard Status LED"]
```

---

## Components & Wiring

### Hardware List
- 1 × ESP32 DevKit (e.g., `ESP32-DevKitC-V4`)
- 2 × LED + 220 Ω resistor (or 1 × 2-channel 5V relay module for AC lamps)
- 1 × LDR Photoresistor module (or LDR + 10 kΩ pull-down/pull-up resistor divider)
- Breadboard & jumper wires

### Pin Mapping

| Component | ESP32 Pin | Notes |
|---|---|---|
| Living Room Light (LED + 220 Ω / Relay IN1) | `GPIO 26` | PWM output in LED mode, digital in relay mode |
| Bedroom Light (LED + 220 Ω / Relay IN2) | `GPIO 27` | PWM output in LED mode, digital in relay mode |
| LDR Module `AO` (Analog Output) | `GPIO 34` | Input-only `ADC1_CH6` (safe to use with Wi-Fi) |
| LDR Module `VCC` | `3V3` | 3.3 V reference keeps ADC within safe range |
| LDR Module `GND` & LED Cathodes | `GND` | Common ground |
| Status Indicator (built-in LED) | `GPIO 2` | Lights up when AUTO mode is active |

> **Safety Note:** If switching real mains (AC) bulbs with a relay module, always isolate high-voltage wiring properly and consult a qualified electrician.

---

## Project Structure

```text
Smart_Home-Light-Control/
├── smart_home_light_control.ino   # Main ESP32 Arduino firmware & embedded dashboard
├── diagram.json                   # Ready-to-run Wokwi circuit schematic
├── wokwi.toml                     # Wokwi VS Code / CLI configuration
├── platformio.ini                 # PlatformIO build configuration
├── simulator/
│   ├── index.html                 # Interactive standalone browser simulator
│   └── server.py                  # Optional local Python REST API simulator
├── .gitignore
├── LICENSE
└── README.md
```

---

## How to Run

### Option 1: Instant Preview (No Hardware / No Installs)
Open [`simulator/index.html`](simulator/index.html) directly in your web browser. You can:
- Drag the simulated **LDR Photoresistor slider** (or click *Bright Day* / *Night / Dark*).
- Enable **Auto (LDR)** and watch hysteresis prevent flickering near the threshold.
- Toggle individual lights, adjust **PWM brightness**, test **10s Demo auto-off timers**, and inspect the live `/api/status` JSON output.

To run the local Python HTTP server mirroring the ESP32 REST API:
```bash
python simulator/server.py
```
Then visit `http://localhost:8080`.

### Option 2: Run in Wokwi Simulator
1. Go to [wokwi.com](https://wokwi.com) and create a new **ESP32** project.
2. Replace the sketch editor contents with [`smart_home_light_control.ino`](smart_home_light_control.ino).
3. Replace `diagram.json` with [`diagram.json`](diagram.json) from this repository.
4. Click **Start Simulation**. The Serial Monitor displays:
   ```text
   Connected! Open http://10.10.0.2
   ```
5. Click the photoresistor module in Wokwi to adjust lux levels and test **AUTO** mode!

> **Tip:** Wokwi's `wokwi-photoresistor-sensor` outputs a **higher ADC value when dark** and a **lower value when bright**. This firmware enables `ldrInvert = true` by default to match Wokwi.

### Option 3: Upload to Real ESP32 Hardware

#### Using Arduino IDE
1. Open `smart_home_light_control.ino` in Arduino IDE (with the **esp32** board package installed).
2. Edit `WIFI_SSID` and `WIFI_PASS` at the top of the sketch to match your Wi-Fi network.
3. If using a relay module instead of LEDs, set `USE_RELAY_MODULE = true` (and `RELAY_ACTIVE_LOW` as needed).
4. If your real LDR divider produces **lower ADC values in the dark**, set `ldrInvert = false` (or toggle it directly in the web UI).
5. Select **ESP32 Dev Module**, upload, open Serial Monitor (`115200` baud), and visit the printed IP address on your phone.

#### Using PlatformIO
```bash
pio run --target upload
pio device monitor
```

---

## REST API Reference

| Endpoint | Method | Parameters | Description |
|---|---|---|---|
| `/` | `GET` | — | Serves the HTML/JS control dashboard |
| `/api/status` | `GET` | — | Returns full JSON status (lights, LDR, config, logs) |
| `/api/light` | `GET` | `id=1\|2`, `action=toggle` or `state=0\|1`, `brightness=5..100` | Toggle, set state, or dim a specific light |
| `/api/auto` | `GET` | `action=toggle` or `state=0\|1` | Enable, disable, or toggle LDR AUTO mode |
| `/api/all` | `GET` | `state=0\|1` | Master All ON / All OFF |
| `/api/timer` | `GET` | `id=1\|2`, `minutes=0..240` | Set auto-off countdown (`0` clears timer) |
| `/api/config` | `GET` | `threshold=0..4095`, `hysteresis=0..1000`, `invert=0\|1` | Update AUTO mode LDR settings live |
| `/toggle` | `GET` | `l=1\|2\|auto` | Legacy endpoint kept for backward compatibility |

### Example Response (`GET /api/status`)
```json
{
  "uptimeSec": 42,
  "ip": "192.168.1.42",
  "rssi": -48,
  "relayMode": false,
  "autoMode": true,
  "ldrRaw": 3200,
  "ldrPercent": 22,
  "isDark": true,
  "darkThreshold": 2000,
  "hysteresis": 200,
  "ldrInvert": true,
  "lights": [
    { "id": 1, "name": "Living Room", "pin": 26, "on": true, "brightness": 100, "timerRemainingSec": 0 },
    { "id": 2, "name": "Bedroom", "pin": 27, "on": true, "brightness": 80, "timerRemainingSec": 0 }
  ],
  "logs": [
    { "id": 2, "uptimeSec": 35, "message": "AUTO mode: room is DARK -> lights ON (LDR=3200)" }
  ]
}
```

---

## Future Enhancements

- MQTT / Home Assistant integration for remote cloud control
- NTP time-based scheduling (sunrise/sunset or daily alarms)
- Persistent configuration using ESP32 `Preferences` (NVS flash)
- PIR motion sensor integration for room occupancy automation
- Voice control via Alexa / Google Assistant webhooks

---

## License

Licensed under the [MIT License](LICENSE).
