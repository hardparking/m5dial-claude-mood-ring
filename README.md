# M5Dial — Claude mood ring

A dancing Space Invader on an [M5Dial](https://docs.m5stack.com/en/core/M5Dial) (ESP32-S3, 240×240 round LCD) that mirrors the state of a [Claude Code](https://claude.com/claude-code) session. Drive it over WiFi from your Claude Code hooks — the invader changes color, animation, and beep for each state.

| State | Invader | Color |
|---|---|---|
| `idle` | slow bob | dim green |
| `thinking` | amber sway | orange |
| `working` | frantic jitter | cyan |
| `waiting` | pulsing bob (screen brightness pulses) | magenta |
| `done` | happy bounce, settles to `idle` after 2.5s | bright green |

## Hardware

- **M5Dial** (M5Stack, ESP32-S3, GC9A01 round LCD, rotary encoder, buzzer)
- USB-C cable for flashing (runs over WiFi once flashed)

## Build & flash

Uses [PlatformIO](https://platformio.org/).

```bash
# 1. Set your WiFi credentials
cp include/config.example.h include/config.h
$EDITOR include/config.h        # set WIFI_SSID / WIFI_PASS / DIAL_HOSTNAME

# 2. Build + flash over USB
pio run -t upload

# 3. Watch the serial log (optional)
pio device monitor
```

On boot the Dial joins WiFi, starts an HTTP server on port 80, and prints its IP + mDNS name to serial. The IP is also shown on the Dial's ring.

> **Note:** PlatformIO's tool manager shells out to `pip`. If your Python is `uv`-managed and has no `pip`, run `pio` from a venv that has one (e.g. `~/.pio-venv/bin/pio`).

## Endpoints

Once on the network, every state has its own route (`GET` or `POST` both work):

```
http://<dial-ip>/idle        http://<dial-ip>/thinking
http://<dial-ip>/working     http://<dial-ip>/waiting
http://<dial-ip>/done
```

Plus:

- `GET /state?s=<state>` — query-param form
- `GET /state/<state>` — path alias
- `GET /status` — JSON health (`state`, `ip`, `rssi`, `heap`)
- `GET /` — browser help page

mDNS makes it reachable at `http://<DIAL_HOSTNAME>.local/` too, though a raw IP is more reliable for sub-second hook timeouts. To keep the IP stable, set a DHCP reservation on your router for the Dial's MAC.

Tap the screen to cycle states manually (self-test, no host needed).

## Wiring into Claude Code hooks

Point your Claude Code hooks at the matching endpoint per event. A minimal fire-and-forget helper:

```bash
#!/bin/bash
# ~/.claude/m5dial-notify.sh <state>
host="$(cat ~/.claude/m5dial.host 2>/dev/null || echo 192.168.1.124)"
curl -s --max-time 0.8 "http://$host/$1" >/dev/null 2>&1 &
exit 0
```

Suggested event → state mapping:

| Claude Code event | State |
|---|---|
| SessionStart | `idle` |
| UserPromptSubmit | `thinking` |
| PreToolUse | `working` |
| PostToolUse | `thinking` |
| Notification | `waiting` |
| Stop | `done` |

## USB serial control

The Dial also accepts a bare state word over USB serial (115200 baud):

```
thinking\n
```

`state:working`, `s=idle` style prefixes are tolerated too.

## Layout

```
platformio.ini          board + build config
include/config.h         your WiFi secrets (gitignored)
include/config.example.h template — copy to config.h
src/main.cpp             firmware (WiFi + HTTP + invader render loop)
```
