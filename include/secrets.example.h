#pragma once

// Copy this file to include/secrets.h and fill in real values.
// include/secrets.h is git-ignored and must never be committed.

// Optional: Wi-Fi credentials used on first boot. Leave empty to use the
// configuration portal (access point) instead.
#define SECRET_WIFI_SSID ""
#define SECRET_WIFI_PASS ""

// Initial password for the web UI (HTTP Basic Auth, user "admin").
// Can be changed later in the web UI.
#define SECRET_WEB_PASS "change-me-web"

// Password for OTA firmware updates (ArduinoOTA).
#define SECRET_OTA_PASS "change-me-ota"
