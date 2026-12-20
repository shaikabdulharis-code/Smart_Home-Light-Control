#!/usr/bin/env python3
"""
Local Python HTTP simulator for Smart Home Light Control (ESP32).
Mirrors the exact REST API endpoints exposed by smart_home_light_control.ino.

Usage:
    python simulator/server.py
Then open http://localhost:8080 in your browser.
"""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse
import json
import threading
import time

PORT = 8080
START_TIME = time.monotonic()
LOCK = threading.Lock()
HTML_PATH = Path(__file__).with_name("index.html")

STATE = {
    "relayMode": False,
    "autoMode": False,
    "autoLightsOn": False,
    "ldrRaw": 1800,
    "darkThreshold": 2000,
    "hysteresis": 200,
    "ldrInvert": True,
    "lights": [
        {"id": 1, "name": "Living Room", "pin": 26, "on": False, "brightness": 100, "timerEnd": 0.0},
        {"id": 2, "name": "Bedroom", "pin": 27, "on": False, "brightness": 100, "timerEnd": 0.0},
    ],
    "logs": [],
    "logId": 0,
}


def uptime_sec() -> int:
    return int(time.monotonic() - START_TIME)


def add_log(msg: str) -> None:
    STATE["logId"] += 1
    STATE["logs"].insert(0, {"id": STATE["logId"], "uptimeSec": uptime_sec(), "message": msg})
    del STATE["logs"][10:]


def is_dark(reading: int) -> bool:
    effective = (4095 - reading) if STATE["ldrInvert"] else reading
    if STATE["autoLightsOn"]:
        return effective < (STATE["darkThreshold"] + STATE["hysteresis"])
    return effective < STATE["darkThreshold"]


def check_timers_and_auto() -> None:
    now = time.monotonic()
    for l in STATE["lights"]:
        if l["timerEnd"] > 0 and now >= l["timerEnd"]:
            l["timerEnd"] = 0.0
            l["on"] = False
            add_log(f"{l['name']} turned OFF (timer expired)")
    if STATE["autoMode"]:
        dark_now = is_dark(STATE["ldrRaw"])
        if (
            dark_now != STATE["autoLightsOn"]
            or STATE["lights"][0]["on"] != dark_now
            or STATE["lights"][1]["on"] != dark_now
        ):
            STATE["autoLightsOn"] = dark_now
            for l in STATE["lights"]:
                l["on"] = dark_now
            add_log(
                f"AUTO mode: room is {'DARK -> lights ON' if dark_now else 'BRIGHT -> lights OFF'} "
                f"(LDR={STATE['ldrRaw']})"
            )


def build_status() -> dict:
    check_timers_and_auto()
    now = time.monotonic()
    ldr = STATE["ldrRaw"]
    effective = (4095 - ldr) if STATE["ldrInvert"] else ldr
    pct = max(0, min(100, round((effective / 4095) * 100)))
    return {
        "uptimeSec": uptime_sec(),
        "ip": f"127.0.0.1:{PORT}",
        "rssi": -48,
        "relayMode": STATE["relayMode"],
        "autoMode": STATE["autoMode"],
        "ldrRaw": ldr,
        "ldrPercent": pct,
        "isDark": is_dark(ldr),
        "darkThreshold": STATE["darkThreshold"],
        "hysteresis": STATE["hysteresis"],
        "ldrInvert": STATE["ldrInvert"],
        "lights": [
            {
                "id": l["id"],
                "name": l["name"],
                "pin": l["pin"],
                "on": l["on"],
                "brightness": l["brightness"],
                "timerRemainingSec": max(0, int(l["timerEnd"] - now)) if l["timerEnd"] > now else 0,
            }
            for l in STATE["lights"]
        ],
        "logs": list(STATE["logs"]),
    }


def first(qs: dict, key: str, default: str = "") -> str:
    vals = qs.get(key)
    return vals[0] if vals else default


def clamp_int(raw: str, lo: int, hi: int, fallback: int) -> int:
    try:
        return max(lo, min(hi, int(raw)))
    except ValueError:
        return fallback


class Handler(BaseHTTPRequestHandler):
    def send_json(self, payload: dict, status: int = 200) -> None:
        body = json.dumps(payload).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self) -> None:
        parsed = urlparse(self.path)
        qs = parse_qs(parsed.query)
        path = parsed.path

        if path == "/":
            body = HTML_PATH.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return

        with LOCK:
            if path == "/api/status":
                self.send_json(build_status())
                return

            if path == "/toggle":
                target = first(qs, "l")
                if target in ("1", "2"):
                    l = STATE["lights"][int(target) - 1]
                    l["on"] = not l["on"]
                    l["timerEnd"] = 0.0
                    STATE["autoMode"] = False
                    add_log(f"{l['name']} toggled {'ON' if l['on'] else 'OFF'}")
                elif target == "auto":
                    STATE["autoMode"] = not STATE["autoMode"]
                    add_log(f"AUTO mode turned {'ON' if STATE['autoMode'] else 'OFF'}")
                self.send_response(302)
                self.send_header("Location", "/")
                self.end_headers()
                return

            if path == "/api/light":
                lid = clamp_int(first(qs, "id"), 0, 99, 0)
                if lid not in (1, 2):
                    self.send_json({"error": "invalid light id"}, 400)
                    return
                l = STATE["lights"][lid - 1]
                action = first(qs, "action")
                if action == "toggle":
                    l["on"] = not l["on"]
                    l["timerEnd"] = 0.0
                    STATE["autoMode"] = False
                    add_log(f"{l['name']} turned {'ON' if l['on'] else 'OFF'} (manual)")
                elif "state" in qs:
                    l["on"] = first(qs, "state") in ("1", "true")
                    l["timerEnd"] = 0.0
                    STATE["autoMode"] = False
                    add_log(f"{l['name']} set {'ON' if l['on'] else 'OFF'} (manual)")
                if "brightness" in qs:
                    l["brightness"] = clamp_int(first(qs, "brightness"), 5, 100, l["brightness"])
                    add_log(f"{l['name']} brightness set to {l['brightness']}%")
                self.send_json(build_status())
                return

            if path == "/api/auto":
                if first(qs, "action") == "toggle":
                    STATE["autoMode"] = not STATE["autoMode"]
                elif "state" in qs:
                    STATE["autoMode"] = first(qs, "state") in ("1", "true")
                if STATE["autoMode"]:
                    dark_now = is_dark(STATE["ldrRaw"])
                    STATE["autoLightsOn"] = dark_now
                    for l in STATE["lights"]:
                        l["on"] = dark_now
                        l["timerEnd"] = 0.0
                    add_log(f"AUTO (LDR) mode enabled -> lights {'ON (dark)' if dark_now else 'OFF (bright)'}")
                else:
                    add_log("AUTO (LDR) mode disabled")
                self.send_json(build_status())
                return

            if path == "/api/all":
                on = first(qs, "state") in ("1", "true")
                STATE["autoMode"] = False
                for l in STATE["lights"]:
                    l["on"] = on
                    l["timerEnd"] = 0.0
                add_log(f"All lights turned {'ON' if on else 'OFF'}")
                self.send_json(build_status())
                return

            if path == "/api/timer":
                lid = clamp_int(first(qs, "id"), 0, 99, 0)
                if lid not in (1, 2):
                    self.send_json({"error": "invalid light id"}, 400)
                    return
                l = STATE["lights"][lid - 1]
                minutes = clamp_int(first(qs, "minutes"), 0, 240, 0)
                if minutes <= 0:
                    l["timerEnd"] = 0.0
                    add_log(f"{l['name']} timer cleared")
                else:
                    l["on"] = True
                    STATE["autoMode"] = False
                    l["timerEnd"] = time.monotonic() + minutes * 60
                    add_log(f"{l['name']} auto-off timer set for {minutes} min")
                self.send_json(build_status())
                return

            if path == "/api/config":
                if "threshold" in qs:
                    STATE["darkThreshold"] = clamp_int(first(qs, "threshold"), 0, 4095, STATE["darkThreshold"])
                if "hysteresis" in qs:
                    STATE["hysteresis"] = clamp_int(first(qs, "hysteresis"), 0, 1000, STATE["hysteresis"])
                if "invert" in qs:
                    STATE["ldrInvert"] = first(qs, "invert") in ("1", "true")
                if "ldr" in qs:
                    STATE["ldrRaw"] = clamp_int(first(qs, "ldr"), 0, 4095, STATE["ldrRaw"])
                add_log(
                    f"Config updated: thr={STATE['darkThreshold']}, "
                    f"hys={STATE['hysteresis']}, inv={1 if STATE['ldrInvert'] else 0}"
                )
                self.send_json(build_status())
                return

        self.send_json({"error": "not found"}, 404)

    def log_message(self, format: str, *args) -> None:
        return


def main() -> None:
    add_log("Python REST API simulator started")
    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print(f"Smart Home Light Control simulator running at http://localhost:{PORT}")
    print("Press Ctrl+C to stop.")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nSimulator stopped.")
        server.server_close()


if __name__ == "__main__":
    main()
