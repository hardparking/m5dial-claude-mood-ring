// config.example.h — template for local secrets.
//
// Copy this file to `config.h` and fill in your own values:
//     cp include/config.example.h include/config.h
//
// `config.h` is gitignored so your WiFi password never lands in the repo.
#pragma once

// WiFi network the Dial joins on boot.
#define WIFI_SSID      "YOUR_WIFI_SSID"
#define WIFI_PASS      "YOUR_WIFI_PASSWORD"

// Hostname + mDNS name. The Dial will be reachable at http://<DIAL_HOSTNAME>.local/
#define DIAL_HOSTNAME  "m5dial-claude"
