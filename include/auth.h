#pragma once

// HTTP Basic Auth for the web UI (user "admin").
// The password is stored in NVS as SHA-256(salt || password) with a random salt; until it
// is changed in the UI, SECRET_WEB_PASS from secrets.h is used.

class AsyncWebServerRequest;

namespace auth {

constexpr const char *USER = "admin";

void begin();
// true if the request carries valid credentials
bool check(AsyncWebServerRequest *req);
// Sends 401 with a Basic challenge if not authorised; returns true when the caller may proceed.
bool require(AsyncWebServerRequest *req);
// Store a new password (already validated). Returns false on NVS error.
bool setPassword(const char *pass);

}  // namespace auth
