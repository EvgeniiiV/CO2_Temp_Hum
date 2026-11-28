#pragma once

// Main web server (station mode only; the setup portal has its own server).
// Static UI files are embedded in the firmware (see web_assets.h).
//
// API (JSON):
//   GET  /api/now        current readings              (public if read_public)
//   GET  /api/status     device / network / sensor     (public if read_public)
//   GET  /api/settings   all settings                  (public if read_public)
//   POST /api/settings   partial update                (auth)
//   POST /api/password   {"new": "..."}                (auth)
//   POST /api/reboot                                   (auth)
//   POST /api/wifi/portal  reboot into setup portal    (auth)

namespace web {
void begin();
bool started();
}  // namespace web
