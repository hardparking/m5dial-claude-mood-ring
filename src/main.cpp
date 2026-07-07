// M5Dial — Claude companion
// Dancing Space Invader that reflects Claude Code's state.
// Two drivers, both live at once:
//   1. USB serial  — send a bare state word + newline, e.g. "thinking\n"
//   2. WiFi HTTP   — GET/POST http://<dial-ip>/<state>   e.g.  curl http://<ip>/working
// States: idle | thinking | working | waiting | done
#include "M5Dial.h"
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include "config.h"   // WIFI_SSID / WIFI_PASS / DIAL_HOSTNAME — copy config.example.h -> config.h

// ---- WiFi ----
WebServer server(80);
String ipStr = "connecting...";
bool   wifiUp = false;
uint32_t lastWifiCheck = 0;

// ---- Classic 11x8 "crab" invader, two animation frames ----
static const char* FRAME_A[8] = {
    "00100000100",
    "00010001000",
    "00111111100",
    "01101110110",
    "11111111111",
    "10111111101",
    "10100000101",
    "00011011000",
};
static const char* FRAME_B[8] = {
    "00100000100",
    "10010001001",
    "10111111101",
    "11101110111",
    "11111111111",
    "01011111010",
    "00100000100",
    "01000000010",
};

static const int GRID_W = 11;
static const int GRID_H = 8;
static const int SCALE  = 12;                 // px per cell
static const int INV_W  = GRID_W * SCALE;     // 132
static const int INV_H  = GRID_H * SCALE;     // 96

// Canvas gives the animated region margin to move without flicker.
static const int CW = 160;
static const int CH = 136;
static int CANVAS_X, CANVAS_Y;                // where the canvas lands on the round LCD

M5Canvas invader(&M5Dial.Display);

enum State { IDLE, THINKING, WORKING, WAITING, DONE };
State state = IDLE;

// Per-state look & feel
struct Look { uint16_t color; uint16_t frameMs; const char* label; };
Look lookFor(State s) {
    switch (s) {
        case THINKING: return { 0xFD20, 240, "thinking" };  // amber
        case WORKING:  return { 0x07FF, 110, "working"  };  // cyan
        case WAITING:  return { 0xF81F, 380, "waiting"  };  // magenta
        case DONE:     return { 0x07E0, 160, "done"     };  // bright green
        case IDLE:
        default:       return { 0x0560, 620, "idle"     };  // dim green
    }
}

uint32_t lastFrameSwap = 0;
bool      frameB       = false;
uint32_t stateEnteredAt = 0;

// Serial line buffer
String rxBuf;

void beepFor(State s) {
    switch (s) {
        case THINKING: M5Dial.Speaker.tone(4200, 40); break;
        case WORKING:  M5Dial.Speaker.tone(6000, 30); break;
        case WAITING:  M5Dial.Speaker.tone(2600, 90); break;
        case DONE:     M5Dial.Speaker.tone(5200, 60); delay(70); M5Dial.Speaker.tone(7000, 80); break;
        case IDLE:
        default:       M5Dial.Speaker.tone(3200, 40); break;
    }
}

void drawStatic(State s) {
    Look lk = lookFor(s);
    // accent ring on the bezel
    M5Dial.Display.fillScreen(TFT_BLACK);
    M5Dial.Display.drawArc(120, 120, 118, 114, 0, 360, lk.color);
    M5Dial.Display.drawArc(120, 120, 117, 116, 0, 360, lk.color);
    // IP / link status across the top so the endpoint is always visible
    M5Dial.Display.setTextDatum(middle_center);
    M5Dial.Display.setTextFont(&fonts::Font0);
    M5Dial.Display.setTextSize(1);
    M5Dial.Display.setTextColor(wifiUp ? 0x8410 : 0xF800, TFT_BLACK);
    M5Dial.Display.drawString(wifiUp ? ipStr.c_str() : "no wifi", 120, 40);
    // state label under the invader
    M5Dial.Display.setTextColor(lk.color, TFT_BLACK);
    M5Dial.Display.setTextFont(&fonts::Orbitron_Light_24);
    M5Dial.Display.setTextSize(1);
    M5Dial.Display.drawString(lk.label, 120, 205);
}

void drawInvaderFrame() {
    Look lk = lookFor(state);
    const char** f = frameB ? FRAME_B : FRAME_A;

    // motion per state
    uint32_t t = millis();
    float ph = (t % 100000) / 1000.0f;
    int dx = 0, dy = 0;
    switch (state) {
        case IDLE:     dy = (int)(5  * sinf(ph * 3.9f)); break;               // slow bob
        case THINKING: dx = (int)(6  * sinf(ph * 6.0f)); dy = (int)(3 * sinf(ph*3.0f)); break;
        case WORKING:  dx = (int)(8  * sinf(ph * 15.0f)); dy = (int)(6 * sinf(ph*17.0f)); break; // frantic
        case WAITING:  dy = (int)(7  * sinf(ph * 4.5f)); break;
        case DONE:     dy = (int)(9  * sinf(ph * 11.0f)); break;              // happy bounce
    }

    invader.fillScreen(TFT_BLACK);
    int ox = (CW - INV_W) / 2 + dx;
    int oy = (CH - INV_H) / 2 + dy;
    for (int row = 0; row < GRID_H; row++) {
        for (int col = 0; col < GRID_W; col++) {
            if (f[row][col] == '1') {
                invader.fillRect(ox + col * SCALE, oy + row * SCALE, SCALE, SCALE, lk.color);
            }
        }
    }
    invader.pushSprite(CANVAS_X, CANVAS_Y);
}

void enterState(State s) {
    state = s;
    frameB = false;
    lastFrameSwap = millis();
    stateEnteredAt = millis();
    drawStatic(s);
    drawInvaderFrame();
    beepFor(s);
    Serial.printf("[claude] -> %s\n", lookFor(s).label);
}

State parseState(const String& w) {
    if (w == "thinking") return THINKING;
    if (w == "working")  return WORKING;
    if (w == "waiting")  return WAITING;
    if (w == "done")     return DONE;
    return IDLE;  // idle + anything unknown
}

void handleLine(String line) {
    line.trim();
    line.toLowerCase();
    if (line.length() == 0) return;
    // tolerate "state:thinking" / "s=thinking" style too
    int eq = line.lastIndexOf('=');
    int co = line.lastIndexOf(':');
    int cut = max(eq, co);
    if (cut >= 0) line = line.substring(cut + 1);
    line.trim();
    enterState(parseState(line));
}

void pollSerial() {
    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\n' || c == '\r') {
            if (rxBuf.length()) { handleLine(rxBuf); rxBuf = ""; }
        } else if (rxBuf.length() < 40) {
            rxBuf += c;
        }
    }
}

// ---- HTTP ----
// Reply with the state we just entered, as tiny JSON, so hooks can assert success.
void replyOk(State s) {
    String body = String("{\"ok\":true,\"state\":\"") + lookFor(s).label + "\"}";
    server.send(200, "application/json", body);
}

// One handler used for every state route; the state is captured per-registration.
void setState(State s) { enterState(s); replyOk(s); }

void handleRoot() {
    String h = "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>";
    h += "<title>M5Dial &middot; Claude mood ring</title>";
    h += "<style>body{font:16px system-ui;background:#0b0b0b;color:#ddd;padding:24px;max-width:560px;margin:auto}";
    h += "code{background:#1c1c1c;padding:2px 6px;border-radius:4px}a{color:#5fd}h1{font-size:20px}li{margin:6px 0}</style>";
    h += "<h1>&#128126; M5Dial — Claude mood ring</h1>";
    h += "<p>Current state: <b>" + String(lookFor(state).label) + "</b> &nbsp;·&nbsp; IP <code>" + ipStr + "</code></p>";
    h += "<p>Drive it — <code>GET</code> or <code>POST</code>, either works:</p><ul>";
    const char* names[] = {"idle","thinking","working","waiting","done"};
    for (auto n : names) {
        h += "<li><code>curl http://" + ipStr + "/" + n + "</code> ";
        h += "&nbsp;<a href='/" + String(n) + "'>test</a></li>";
    }
    h += "</ul><p>Also: <code>/state?s=thinking</code> &nbsp;·&nbsp; <code>/status</code> (JSON)</p>";
    server.send(200, "text/html", h);
}

void handleStatus() {
    String body = String("{\"state\":\"") + lookFor(state).label +
                  "\",\"ip\":\"" + ipStr +
                  "\",\"rssi\":" + String(WiFi.RSSI()) +
                  ",\"heap\":" + String(ESP.getFreeHeap()) + "}";
    server.send(200, "application/json", body);
}

// /state?s=working  (query-param form, handy for some hook systems)
void handleStateQuery() {
    if (server.hasArg("s")) {
        String w = server.arg("s"); w.toLowerCase();
        enterState(parseState(w));
        replyOk(state);
    } else {
        server.send(400, "application/json", "{\"ok\":false,\"err\":\"missing ?s=<state>\"}");
    }
}

void registerRoutes() {
    // Dedicated per-state routes, both verbs.
    struct R { const char* path; State s; };
    static const R routes[] = {
        {"/idle", IDLE}, {"/thinking", THINKING}, {"/working", WORKING},
        {"/waiting", WAITING}, {"/done", DONE},
    };
    for (auto& r : routes) {
        State s = r.s;
        server.on(r.path, HTTP_GET,  [s]() { setState(s); });
        server.on(r.path, HTTP_POST, [s]() { setState(s); });
        // /state/<name> alias
        server.on(String("/state/") + (lookFor(s).label), HTTP_GET,  [s]() { setState(s); });
        server.on(String("/state/") + (lookFor(s).label), HTTP_POST, [s]() { setState(s); });
    }
    server.on("/state", HTTP_GET,  handleStateQuery);
    server.on("/state", HTTP_POST, handleStateQuery);
    server.on("/status", handleStatus);
    server.on("/", handleRoot);
    server.onNotFound([]() { server.send(404, "application/json", "{\"ok\":false,\"err\":\"unknown route\"}"); });
}

void startWifi() {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);                 // keep the HTTP server responsive
    WiFi.setHostname(DIAL_HOSTNAME);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.printf("[claude] wifi: joining \"%s\" ...\n", WIFI_SSID);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
        delay(250);
        M5Dial.update();                  // keep the UI/touch alive during the join
    }
    if (WiFi.status() == WL_CONNECTED) {
        wifiUp = true;
        ipStr  = WiFi.localIP().toString();
        // Stable name so hooks don't depend on a DHCP-assigned IP:
        //   http://<DIAL_HOSTNAME>.local/<state>
        if (MDNS.begin(DIAL_HOSTNAME)) {
            MDNS.addService("http", "tcp", 80);
            Serial.printf("[claude] mDNS: http://%s.local/\n", DIAL_HOSTNAME);
        } else {
            Serial.println("[claude] mDNS: start FAILED (IP still works)");
        }
        Serial.printf("[claude] wifi up: http://%s/\n", ipStr.c_str());
    } else {
        wifiUp = false;
        ipStr  = "no wifi";
        Serial.println("[claude] wifi: join FAILED (serial still works; will retry)");
    }
}

void setup() {
    auto cfg = M5.config();
    M5Dial.begin(cfg, false, false);   // no encoder/RFID needed here

    Serial.begin(115200);
    Serial.println("\n[claude] M5Dial companion boot ok");
    Serial.println("[claude] send: idle|thinking|working|waiting|done");

    CANVAS_X = (240 - CW) / 2;
    CANVAS_Y = (240 - CH) / 2 - 6;
    invader.setColorDepth(16);
    if (!invader.createSprite(CW, CH)) {
        Serial.println("[claude] WARN sprite alloc failed");
    }

    M5Dial.Display.setBrightness(190);
    enterState(IDLE);          // draw something immediately

    startWifi();
    registerRoutes();
    server.begin();
    Serial.println("[claude] http server up on :80");
    enterState(IDLE);          // redraw so the IP shows on the ring
}

void loop() {
    M5Dial.update();
    pollSerial();
    if (wifiUp) server.handleClient();

    // cheap WiFi watchdog — re-join if we drop, every 10s
    uint32_t nowc = millis();
    if (nowc - lastWifiCheck > 10000) {
        lastWifiCheck = nowc;
        bool up = (WiFi.status() == WL_CONNECTED);
        if (up != wifiUp) {                       // link state changed
            wifiUp = up;
            ipStr = up ? WiFi.localIP().toString() : "no wifi";
            drawStatic(state);                    // refresh the IP banner
        }
        if (!up) WiFi.reconnect();
    }

    Look lk = lookFor(state);
    uint32_t now = millis();
    if (now - lastFrameSwap >= lk.frameMs) {
        lastFrameSwap = now;
        frameB = !frameB;
    }
    drawInvaderFrame();

    // brightness pulse while waiting on you
    if (state == WAITING) {
        float p = (sinf((now % 100000) / 1000.0f * 4.5f) + 1.0f) * 0.5f;  // 0..1
        M5Dial.Display.setBrightness((uint8_t)(70 + p * 150));
    } else {
        M5Dial.Display.setBrightness(190);
    }

    // "done" celebrates, then settles back to idle
    if (state == DONE && now - stateEnteredAt > 2500) {
        enterState(IDLE);
    }

    // tap toggles a quick self-test cycle (handy without a host)
    auto tp = M5Dial.Touch.getDetail();
    if (tp.wasPressed()) {
        enterState((State)((state + 1) % 5));
    }

    delay(16);  // ~60fps ceiling
}
