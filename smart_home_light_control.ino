/*
  Project: Smart Home Light Control (ESP32)
  Author:  Shaik Abdul Haris (Codtech IT Solutions - IoT Internship, Task 1)
  Repo:    https://github.com/shaikabdulharis-code/Smart_Home-Light-Control

  Features:
  - Control 2 room lights (Living Room & Bedroom) from a modern responsive web dashboard
  - Supports both LED PWM dimming and 2-channel Relay (active-HIGH / active-LOW)
  - AUTO mode using an LDR photoresistor with hysteresis (prevents flickering)
  - Timer / Auto-Off countdown per light (minutes)
  - Master All ON / All OFF controls
  - Configurable dark threshold and hysteresis from the web UI
  - REST JSON API (/api/status, /api/light, /api/auto, /api/all, /api/config, /api/timer)
  - Rolling event log exposed via /api/status
  - Smoothly supports both ESP32 Arduino Core 2.x and 3.x
  - Ready for Wokwi simulator (WiFi SSID: "Wokwi-GUEST", empty password)
*/

#include <WiFi.h>
#include <WebServer.h>

// ===================== USER CONFIGURATION =====================
const char* WIFI_SSID = "Wokwi-GUEST"; // Change to your Wi-Fi SSID for real hardware
const char* WIFI_PASS = "";            // Change to your Wi-Fi password for real hardware

// Hardware mode: set to true if driving a relay module (digital ON/OFF only)
// Set to false for LEDs with smooth PWM brightness dimming
const bool USE_RELAY_MODULE = false;
// Only applies when USE_RELAY_MODULE == true (many relay boards are active-LOW)
const bool RELAY_ACTIVE_LOW = true;

// Pin assignments (matches starter wiring and Wokwi diagram.json)
const int LIGHT1_PIN = 26; // Living Room LED / Relay IN1
const int LIGHT2_PIN = 27; // Bedroom LED / Relay IN2
const int LDR_PIN    = 34; // Photoresistor (LDR) analog output (ADC1_CH6)
const int STATUS_LED = 2;  // Onboard ESP32 blue LED (Wi-Fi / Auto heartbeat)

// PWM configuration (used when USE_RELAY_MODULE == false)
const int PWM_FREQ   = 5000;
const int PWM_RES    = 8;    // 0-255 duty cycle
const int PWM_CH1    = 0;    // ESP32 Core 2.x channel
const int PWM_CH2    = 1;

// Default LDR AUTO mode thresholds (ADC range: 0 = very dark, 4095 = very bright)
// Note: In Wokwi photoresistor module, darker => higher AO voltage (or inverse depending
// on divider wiring). Toggle `ldrInvert` from the UI or set below to match your sensor.
int  darkThreshold = 2000;
int  hysteresis    = 200;
bool ldrInvert     = true; // true: higher ADC reading = darker (matches Wokwi photoresistor module)

// ===================== RUNTIME STATE =====================
struct LightState {
  const char* name;
  int pin;
  int pwmChannel;
  bool on;
  int brightness;              // 0-100 (%)
  unsigned long timerEndMs;    // 0 = no active timer
};

LightState lights[2] = {
  { "Living Room", LIGHT1_PIN, PWM_CH1, false, 100, 0 },
  { "Bedroom",     LIGHT2_PIN, PWM_CH2, false, 100, 0 }
};

bool autoMode = false;
bool autoLightsOn = false;
int  lastRawLdr = 0;
int  smoothedLdr = 0;
unsigned long lastLdrReadMs = 0;
unsigned long lastLogId = 0;

const int MAX_LOGS = 10;
struct LogEntry {
  unsigned long id;
  unsigned long uptimeSec;
  String message;
};
LogEntry eventLogs[MAX_LOGS];
int logIndex = 0;
int logCount = 0;

WebServer server(80);

// ===================== HELPER FUNCTIONS =====================
void addLog(const String& msg) {
  lastLogId++;
  eventLogs[logIndex].id = lastLogId;
  eventLogs[logIndex].uptimeSec = millis() / 1000UL;
  eventLogs[logIndex].message = msg;
  logIndex = (logIndex + 1) % MAX_LOGS;
  if (logCount < MAX_LOGS) logCount++;
  Serial.printf("[%lus] %s\n", millis() / 1000UL, msg.c_str());
}

void writeLightOutput(const LightState& l) {
  if (USE_RELAY_MODULE) {
    bool level = RELAY_ACTIVE_LOW ? !l.on : l.on;
    digitalWrite(l.pin, level ? HIGH : LOW);
  } else {
    int duty = l.on ? map(constrain(l.brightness, 0, 100), 0, 100, 0, 255) : 0;
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWrite(l.pin, duty);
#else
    ledcWrite(l.pwmChannel, duty);
#endif
  }
}

void applyAllOutputs() {
  writeLightOutput(lights[0]);
  writeLightOutput(lights[1]);
  digitalWrite(STATUS_LED, autoMode ? HIGH : LOW);
}

int readFilteredLdr() {
  long sum = 0;
  for (int i = 0; i < 8; i++) {
    sum += analogRead(LDR_PIN);
  }
  int avg = (int)(sum / 8);
  lastRawLdr = avg;
  if (smoothedLdr == 0) {
    smoothedLdr = avg;
  } else {
    // Exponential moving average for stable readings
    smoothedLdr = (smoothedLdr * 3 + avg) / 4;
  }
  return smoothedLdr;
}

bool isEnvironmentDark(int reading) {
  // Effective darkness score: lower value = darker
  int effective = ldrInvert ? (4095 - reading) : reading;
  if (autoLightsOn) {
    // Stay ON until reading rises above threshold + hysteresis
    return effective < (darkThreshold + hysteresis);
  }
  // Turn ON once reading falls below threshold
  return effective < darkThreshold;
}

int getLightPercent(int reading) {
  int effective = ldrInvert ? (4095 - reading) : reading;
  return constrain(map(effective, 0, 4095, 0, 100), 0, 100);
}

String escapeJson(const String& input) {
  String out;
  out.reserve(input.length() + 4);
  for (size_t i = 0; i < input.length(); i++) {
    char c = input[i];
    if (c == '\\' || c == '"') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      // skip
    } else {
      out += c;
    }
  }
  return out;
}

unsigned long getRemainingSeconds(const LightState& l) {
  if (l.timerEndMs == 0) return 0;
  long diff = (long)(l.timerEndMs - millis());
  return diff > 0 ? (unsigned long)(diff / 1000L) : 0;
}

String buildStatusJson() {
  int ldr = readFilteredLdr();
  int lightPct = getLightPercent(ldr);

  String json = "{";
  json += "\"uptimeSec\":" + String(millis() / 1000UL) + ",";
  json += "\"ip\":\"" + WiFi.localIP().toString() + "\",";
  json += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  json += "\"relayMode\":" + String(USE_RELAY_MODULE ? "true" : "false") + ",";
  json += "\"autoMode\":" + String(autoMode ? "true" : "false") + ",";
  json += "\"ldrRaw\":" + String(ldr) + ",";
  json += "\"ldrPercent\":" + String(lightPct) + ",";
  json += "\"isDark\":" + String(isEnvironmentDark(ldr) ? "true" : "false") + ",";
  json += "\"darkThreshold\":" + String(darkThreshold) + ",";
  json += "\"hysteresis\":" + String(hysteresis) + ",";
  json += "\"ldrInvert\":" + String(ldrInvert ? "true" : "false") + ",";

  json += "\"lights\":[";
  for (int i = 0; i < 2; i++) {
    if (i > 0) json += ",";
    json += "{";
    json += "\"id\":" + String(i + 1) + ",";
    json += "\"name\":\"" + String(lights[i].name) + "\",";
    json += "\"pin\":" + String(lights[i].pin) + ",";
    json += "\"on\":" + String(lights[i].on ? "true" : "false") + ",";
    json += "\"brightness\":" + String(lights[i].brightness) + ",";
    json += "\"timerRemainingSec\":" + String(getRemainingSeconds(lights[i]));
    json += "}";
  }
  json += "],";

  json += "\"logs\":[";
  for (int i = 0; i < logCount; i++) {
    int idx = (logIndex - 1 - i + MAX_LOGS) % MAX_LOGS;
    if (i > 0) json += ",";
    json += "{";
    json += "\"id\":" + String(eventLogs[idx].id) + ",";
    json += "\"uptimeSec\":" + String(eventLogs[idx].uptimeSec) + ",";
    json += "\"message\":\"" + escapeJson(eventLogs[idx].message) + "\"";
    json += "}";
  }
  json += "]";
  json += "}";
  return json;
}

// ===================== WEB DASHBOARD HTML =====================
const char DASHBOARD_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Smart Home Light Control — ESP32</title>
<style>
  :root {
    --bg: #0f172a;
    --card: #1e293b;
    --card-border: #334155;
    --text: #f1f5f9;
    --muted: #94a3b8;
    --accent: #38bdf8;
    --on: #22c55e;
    --on-glow: rgba(34, 197, 94, 0.25);
    --amber: #f59e0b;
    --danger: #ef4444;
  }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body {
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    background: radial-gradient(circle at top, #172554 0%, var(--bg) 55%);
    color: var(--text);
    min-height: 100vh;
    padding: 20px 14px 40px;
  }
  .container { max-width: 760px; margin: 0 auto; }
  header {
    display: flex; flex-wrap: wrap; justify-content: space-between; align-items: center;
    gap: 12px; margin-bottom: 18px; padding-bottom: 14px; border-bottom: 1px solid var(--card-border);
  }
  .title h1 { font-size: 1.4rem; font-weight: 700; letter-spacing: -0.02em; }
  .title p { font-size: 0.85rem; color: var(--muted); margin-top: 2px; }
  .status-pill {
    display: inline-flex; align-items: center; gap: 7px;
    background: rgba(34, 197, 94, 0.14); color: #86efac;
    border: 1px solid rgba(34, 197, 94, 0.35);
    padding: 6px 12px; border-radius: 999px; font-size: 0.8rem; font-weight: 600;
  }
  .dot { width: 8px; height: 8px; border-radius: 50%; background: var(--on); }
  .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(290px, 1fr)); gap: 14px; }
  .card {
    background: var(--card); border: 1px solid var(--card-border);
    border-radius: 16px; padding: 18px; box-shadow: 0 10px 25px rgba(0,0,0,0.25);
  }
  .card.lit { border-color: rgba(34, 197, 94, 0.6); box-shadow: 0 0 24px var(--on-glow); }
  .card-head { display: flex; justify-content: space-between; align-items: center; margin-bottom: 14px; }
  .room-name { font-size: 1.05rem; font-weight: 600; }
  .pin-tag { font-size: 0.72rem; color: var(--muted); background: #0f172a; padding: 3px 8px; border-radius: 6px; }
  .bulb {
    width: 42px; height: 42px; border-radius: 50%;
    background: #334155; display: flex; align-items: center; justify-content: center;
    font-size: 1.25rem; transition: all 0.25s ease;
  }
  .card.lit .bulb { background: #fde047; color: #713f12; box-shadow: 0 0 20px rgba(253, 224, 71, 0.65); }
  .btn {
    border: none; border-radius: 10px; padding: 11px 14px;
    font-size: 0.9rem; font-weight: 600; cursor: pointer;
    transition: transform 0.1s ease, opacity 0.2s ease, background 0.2s ease;
    color: #fff; background: #475569;
  }
  .btn:active { transform: scale(0.98); }
  .btn-block { width: 100%; }
  .btn-on { background: var(--on); color: #052e16; }
  .btn-accent { background: var(--accent); color: #082f49; }
  .btn-amber { background: var(--amber); color: #451a03; }
  .btn-danger { background: var(--danger); color: #fff; }
  .btn-sm { padding: 7px 11px; font-size: 0.8rem; border-radius: 8px; }
  .control-row { margin-top: 12px; }
  .control-row label {
    display: flex; justify-content: space-between; font-size: 0.82rem; color: var(--muted); margin-bottom: 6px;
  }
  input[type=range] { width: 100%; accent-color: var(--accent); cursor: pointer; }
  .timer-row { display: flex; gap: 6px; flex-wrap: wrap; margin-top: 10px; }
  .timer-badge { font-size: 0.78rem; color: #fde047; margin-top: 8px; min-height: 16px; }
  .full { margin-top: 14px; }
  .meter {
    height: 12px; background: #0f172a; border-radius: 999px; overflow: hidden; margin: 10px 0 8px;
    border: 1px solid var(--card-border); position: relative;
  }
  .meter-fill { height: 100%; background: linear-gradient(90deg, #1d4ed8, #38bdf8, #fde047); transition: width 0.3s ease; }
  .stats { display: grid; grid-template-columns: repeat(3, 1fr); gap: 8px; margin-top: 10px; }
  .stat { background: #0f172a; border: 1px solid #263449; border-radius: 10px; padding: 10px; text-align: center; }
  .stat .v { font-size: 1.05rem; font-weight: 700; color: var(--accent); }
  .stat .k { font-size: 0.72rem; color: var(--muted); margin-top: 2px; }
  .actions { display: flex; gap: 8px; flex-wrap: wrap; margin-top: 12px; }
  .config-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; margin-top: 10px; }
  .input-box label { display: block; font-size: 0.78rem; color: var(--muted); margin-bottom: 4px; }
  .input-box input[type=number] {
    width: 100%; background: #0f172a; border: 1px solid var(--card-border);
    color: var(--text); border-radius: 8px; padding: 8px; font-size: 0.9rem;
  }
  .check-row { display: flex; align-items: center; gap: 8px; margin-top: 10px; font-size: 0.85rem; color: var(--muted); }
  .log-list { list-style: none; max-height: 180px; overflow-y: auto; margin-top: 8px; }
  .log-list li {
    font-size: 0.82rem; padding: 7px 10px; border-bottom: 1px solid #263449;
    display: flex; gap: 10px; color: #cbd5e1;
  }
  .log-list li:last-child { border-bottom: none; }
  .log-time { color: var(--accent); font-family: monospace; min-width: 48px; }
  footer { text-align: center; color: var(--muted); font-size: 0.78rem; margin-top: 20px; }
</style>
</head>
<body>
<div class="container">
  <header>
    <div class="title">
      <h1>Smart Home Light Control</h1>
      <p>ESP32 Web Dashboard &bull; Manual, PWM Dimming &amp; LDR Automation</p>
    </div>
    <div class="status-pill" id="connPill"><span class="dot"></span><span id="connText">Connecting...</span></div>
  </header>

  <div class="grid" id="lightsGrid"></div>

  <div class="card full">
    <div class="card-head" style="margin-bottom:8px;">
      <div>
        <div class="room-name">Master Controls &amp; AUTO Mode (LDR)</div>
        <div style="font-size:0.8rem;color:var(--muted);" id="autoDesc">Manual control active</div>
      </div>
      <span class="pin-tag">LDR GPIO 34</span>
    </div>
    <div class="meter"><div class="meter-fill" id="ldrFill" style="width:0%"></div></div>
    <div class="stats">
      <div class="stat"><div class="v" id="ldrRaw">0</div><div class="k">ADC Raw (0-4095)</div></div>
      <div class="stat"><div class="v" id="ldrPct">0%</div><div class="k">Ambient Brightness</div></div>
      <div class="stat"><div class="v" id="envState">--</div><div class="k">Room Status</div></div>
    </div>
    <div class="actions">
      <button class="btn" id="autoBtn" onclick="toggleAuto()">Auto (LDR): OFF</button>
      <button class="btn btn-on" onclick="setAll(1)">All ON</button>
      <button class="btn btn-danger" onclick="setAll(0)">All OFF</button>
    </div>
  </div>

  <div class="card full">
    <div class="room-name">AUTO Mode Settings</div>
    <div class="config-grid">
      <div class="input-box">
        <label for="thrInput">Dark Threshold (0-4095)</label>
        <input type="number" id="thrInput" min="0" max="4095" step="50" value="2000">
      </div>
      <div class="input-box">
        <label for="hysInput">Hysteresis Band (0-1000)</label>
        <input type="number" id="hysInput" min="0" max="1000" step="25" value="200">
      </div>
    </div>
    <div class="check-row">
      <input type="checkbox" id="invInput">
      <label for="invInput">Invert LDR logic (enable if higher ADC value means darker)</label>
    </div>
    <div class="actions">
      <button class="btn btn-accent btn-sm" onclick="saveConfig()">Save Settings</button>
    </div>
  </div>

  <div class="card full">
    <div class="card-head" style="margin-bottom:4px;">
      <div class="room-name">Activity Log</div>
      <span class="pin-tag" id="uptimeTag">Uptime: 0s</span>
    </div>
    <ul class="log-list" id="logList"><li>Waiting for device data...</li></ul>
  </div>

  <footer>Codtech IT Solutions &bull; IoT Internship Task 1 &bull; ESP32 Smart Home</footer>
</div>

<script>
let configLoaded = false;

function escapeHtml(text) {
  return String(text).replace(/[&<>"']/g, ch => ({
    "&": "&amp;", "<": "&lt;", ">": "&gt;", "\"": "&quot;", "'": "&#39;"
  }[ch]));
}

function formatSec(sec) {
  if (sec <= 0) return "";
  const m = Math.floor(sec / 60);
  const s = sec % 60;
  return m > 0 ? `${m}m ${s}s` : `${s}s`;
}

async function api(path) {
  try {
    const res = await fetch(path);
    const data = await res.json();
    render(data);
    document.getElementById("connText").textContent = "ESP32 Online";
  } catch (e) {
    document.getElementById("connText").textContent = "Reconnecting...";
  }
}

function toggleLight(id) { api(`/api/light?id=${id}&action=toggle`); }
function setBrightness(id, val) {
  const lbl = document.getElementById(`brLbl-${id}`);
  if (lbl) lbl.textContent = val + "%";
}
function commitBrightness(id, val) { api(`/api/light?id=${id}&brightness=${val}`); }
function setTimer(id, min) { api(`/api/timer?id=${id}&minutes=${min}`); }
function toggleAuto() { api("/api/auto?action=toggle"); }
function setAll(state) { api(`/api/all?state=${state}`); }
function saveConfig() {
  const thr = document.getElementById("thrInput").value;
  const hys = document.getElementById("hysInput").value;
  const inv = document.getElementById("invInput").checked ? 1 : 0;
  api(`/api/config?threshold=${thr}&hysteresis=${hys}&invert=${inv}`);
}

function render(d) {
  const grid = document.getElementById("lightsGrid");
  if (grid.children.length !== d.lights.length) {
    grid.innerHTML = d.lights.map(l => `
      <div class="card" id="card-${l.id}">
        <div class="card-head">
          <div>
            <div class="room-name">${l.name}</div>
            <span class="pin-tag">GPIO ${l.pin} ${d.relayMode ? "• Relay" : "• PWM LED"}</span>
          </div>
          <div class="bulb" id="bulb-${l.id}">&#128161;</div>
        </div>
        <button class="btn btn-block" id="btn-${l.id}" onclick="toggleLight(${l.id})"></button>
        ${d.relayMode ? "" : `
        <div class="control-row">
          <label><span>Brightness</span><span id="brLbl-${l.id}">${l.brightness}%</span></label>
          <input type="range" id="br-${l.id}" min="5" max="100" value="${l.brightness}"
            oninput="setBrightness(${l.id}, this.value)"
            onchange="commitBrightness(${l.id}, this.value)">
        </div>`}
        <div class="timer-row">
          <button class="btn btn-sm" onclick="setTimer(${l.id}, 1)">1m Off</button>
          <button class="btn btn-sm" onclick="setTimer(${l.id}, 5)">5m Off</button>
          <button class="btn btn-sm" onclick="setTimer(${l.id}, 15)">15m Off</button>
          <button class="btn btn-sm" onclick="setTimer(${l.id}, 0)">Clear</button>
        </div>
        <div class="timer-badge" id="tmr-${l.id}"></div>
      </div>
    `).join("");
  }

  d.lights.forEach(l => {
    const card = document.getElementById(`card-${l.id}`);
    const btn = document.getElementById(`btn-${l.id}`);
    const tmr = document.getElementById(`tmr-${l.id}`);
    card.classList.toggle("lit", l.on);
    btn.className = "btn btn-block " + (l.on ? "btn-on" : "");
    btn.textContent = l.on ? "Turn OFF (Currently ON)" : "Turn ON (Currently OFF)";
    const br = document.getElementById(`br-${l.id}`);
    if (br && document.activeElement !== br) {
      br.value = l.brightness;
      const lbl = document.getElementById(`brLbl-${l.id}`);
      if (lbl) lbl.textContent = l.brightness + "%";
    }
    tmr.textContent = l.timerRemainingSec > 0 ? `Auto-off in ${formatSec(l.timerRemainingSec)}` : "";
  });

  document.getElementById("ldrRaw").textContent = d.ldrRaw;
  document.getElementById("ldrPct").textContent = d.ldrPercent + "%";
  document.getElementById("ldrFill").style.width = d.ldrPercent + "%";
  document.getElementById("envState").textContent = d.isDark ? "DARK" : "BRIGHT";
  document.getElementById("uptimeTag").textContent = `Uptime: ${d.uptimeSec}s`;

  const autoBtn = document.getElementById("autoBtn");
  autoBtn.className = "btn " + (d.autoMode ? "btn-amber" : "");
  autoBtn.textContent = "Auto (LDR): " + (d.autoMode ? "ON" : "OFF");
  document.getElementById("autoDesc").textContent = d.autoMode
    ? `Automatic control active (threshold: ${d.darkThreshold}, hysteresis: ±${d.hysteresis})`
    : "Manual control active";

  if (!configLoaded) {
    document.getElementById("thrInput").value = d.darkThreshold;
    document.getElementById("hysInput").value = d.hysteresis;
    document.getElementById("invInput").checked = d.ldrInvert;
    configLoaded = true;
  }

  const logList = document.getElementById("logList");
  logList.innerHTML = d.logs.length
    ? d.logs.map(e => `<li><span class="log-time">+${e.uptimeSec}s</span><span>${escapeHtml(e.message)}</span></li>`).join("")
    : "<li>No events yet.</li>";
}

api("/api/status");
setInterval(() => api("/api/status"), 2000);
</script>
</body>
</html>
)rawliteral";

// ===================== HTTP ROUTE HANDLERS =====================
void sendStatus() {
  server.send(200, "application/json", buildStatusJson());
}

void handleRoot() {
  server.send_P(200, "text/html", DASHBOARD_HTML);
}

// Legacy endpoint preserved for backward compatibility with original README/sketch
void handleLegacyToggle() {
  String l = server.arg("l");
  if (l == "1") {
    lights[0].on = !lights[0].on;
    lights[0].timerEndMs = 0;
    autoMode = false;
    addLog("Living Room toggled " + String(lights[0].on ? "ON" : "OFF"));
  } else if (l == "2") {
    lights[1].on = !lights[1].on;
    lights[1].timerEndMs = 0;
    autoMode = false;
    addLog("Bedroom toggled " + String(lights[1].on ? "ON" : "OFF"));
  } else if (l == "auto") {
    autoMode = !autoMode;
    addLog("AUTO mode turned " + String(autoMode ? "ON" : "OFF"));
  }
  applyAllOutputs();
  server.sendHeader("Location", "/");
  server.send(302);
}

void handleApiLight() {
  int id = server.arg("id").toInt();
  if (id < 1 || id > 2) {
    server.send(400, "application/json", "{\"error\":\"invalid light id\"}");
    return;
  }
  LightState& l = lights[id - 1];

  if (server.hasArg("action") && server.arg("action") == "toggle") {
    l.on = !l.on;
    l.timerEndMs = 0;
    autoMode = false;
    addLog(String(l.name) + " turned " + (l.on ? "ON" : "OFF") + " (manual)");
  } else if (server.hasArg("state")) {
    l.on = (server.arg("state") == "1" || server.arg("state") == "true");
    l.timerEndMs = 0;
    autoMode = false;
    addLog(String(l.name) + " set " + (l.on ? "ON" : "OFF") + " (manual)");
  }

  if (server.hasArg("brightness")) {
    l.brightness = constrain(server.arg("brightness").toInt(), 5, 100);
    addLog(String(l.name) + " brightness set to " + String(l.brightness) + "%");
  }

  applyAllOutputs();
  sendStatus();
}

void handleApiAuto() {
  String action = server.arg("action");
  if (action == "toggle") {
    autoMode = !autoMode;
  } else if (server.hasArg("state")) {
    autoMode = (server.arg("state") == "1" || server.arg("state") == "true");
  }
  if (autoMode) {
    int ldr = readFilteredLdr();
    autoLightsOn = isEnvironmentDark(ldr);
    lights[0].on = autoLightsOn;
    lights[1].on = autoLightsOn;
    lights[0].timerEndMs = 0;
    lights[1].timerEndMs = 0;
    addLog("AUTO (LDR) mode enabled -> lights " + String(autoLightsOn ? "ON (dark)" : "OFF (bright)"));
  } else {
    addLog("AUTO (LDR) mode disabled");
  }
  applyAllOutputs();
  sendStatus();
}

void handleApiAll() {
  bool state = (server.arg("state") == "1" || server.arg("state") == "true");
  autoMode = false;
  for (int i = 0; i < 2; i++) {
    lights[i].on = state;
    lights[i].timerEndMs = 0;
  }
  addLog("All lights turned " + String(state ? "ON" : "OFF"));
  applyAllOutputs();
  sendStatus();
}

void handleApiTimer() {
  int id = server.arg("id").toInt();
  int minutes = server.arg("minutes").toInt();
  if (id < 1 || id > 2) {
    server.send(400, "application/json", "{\"error\":\"invalid light id\"}");
    return;
  }
  LightState& l = lights[id - 1];
  if (minutes <= 0) {
    l.timerEndMs = 0;
    addLog(String(l.name) + " timer cleared");
  } else {
    minutes = constrain(minutes, 1, 240);
    l.on = true;
    autoMode = false;
    l.timerEndMs = millis() + (unsigned long)minutes * 60000UL;
    addLog(String(l.name) + " auto-off timer set for " + String(minutes) + " min");
  }
  applyAllOutputs();
  sendStatus();
}

void handleApiConfig() {
  if (server.hasArg("threshold")) {
    darkThreshold = constrain(server.arg("threshold").toInt(), 0, 4095);
  }
  if (server.hasArg("hysteresis")) {
    hysteresis = constrain(server.arg("hysteresis").toInt(), 0, 1000);
  }
  if (server.hasArg("invert")) {
    ldrInvert = (server.arg("invert") == "1" || server.arg("invert") == "true");
  }
  addLog("Config updated: thr=" + String(darkThreshold) + ", hys=" + String(hysteresis) + ", inv=" + String(ldrInvert ? "1" : "0"));
  sendStatus();
}

// ===================== SETUP & LOOP =====================
void setupHardware() {
  pinMode(STATUS_LED, OUTPUT);
  pinMode(LDR_PIN, INPUT);
  analogReadResolution(12);

  for (int i = 0; i < 2; i++) {
    if (USE_RELAY_MODULE) {
      pinMode(lights[i].pin, OUTPUT);
    } else {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
      ledcAttach(lights[i].pin, PWM_FREQ, PWM_RES);
#else
      ledcSetup(lights[i].pwmChannel, PWM_FREQ, PWM_RES);
      ledcAttachPin(lights[i].pin, lights[i].pwmChannel);
#endif
    }
  }
  applyAllOutputs();
}

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 60) {
    delay(300);
    Serial.print(".");
    attempts++;
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nConnected! Open http://" + WiFi.localIP().toString());
    addLog("WiFi connected: " + WiFi.localIP().toString());
  } else {
    Serial.println("\nWiFi connection timed out. Restart or verify credentials.");
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n=== Smart Home Light Control (ESP32) ===");
  setupHardware();
  connectWiFi();

  server.on("/", handleRoot);
  server.on("/toggle", handleLegacyToggle);
  server.on("/api/status", sendStatus);
  server.on("/api/light", handleApiLight);
  server.on("/api/auto", handleApiAuto);
  server.on("/api/all", handleApiAll);
  server.on("/api/timer", handleApiTimer);
  server.on("/api/config", handleApiConfig);
  server.onNotFound([]() {
    server.send(404, "application/json", "{\"error\":\"not found\"}");
  });

  server.begin();
  addLog("HTTP dashboard server started on port 80");
}

void loop() {
  server.handleClient();

  unsigned long now = millis();

  // Check active auto-off timers
  for (int i = 0; i < 2; i++) {
    if (lights[i].timerEndMs > 0 && (long)(now - lights[i].timerEndMs) >= 0) {
      lights[i].timerEndMs = 0;
      lights[i].on = false;
      addLog(String(lights[i].name) + " turned OFF (timer expired)");
      applyAllOutputs();
    }
  }

  // Sample LDR every 250 ms and apply AUTO mode with hysteresis
  if (now - lastLdrReadMs >= 250) {
    lastLdrReadMs = now;
    int ldr = readFilteredLdr();
    if (autoMode) {
      bool darkNow = isEnvironmentDark(ldr);
      if (darkNow != autoLightsOn || lights[0].on != darkNow || lights[1].on != darkNow) {
        autoLightsOn = darkNow;
        lights[0].on = darkNow;
        lights[1].on = darkNow;
        addLog("AUTO mode: room is " + String(darkNow ? "DARK -> lights ON" : "BRIGHT -> lights OFF") +
               " (LDR=" + String(ldr) + ")");
        applyAllOutputs();
      }
    }
  }
}
