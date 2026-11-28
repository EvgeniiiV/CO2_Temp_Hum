#include "auth.h"

#include <ESPAsyncWebServer.h>
#include <Preferences.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>
#include <string.h>

#include "log.h"
#include "secrets_select.h"

static const char *TAG = "auth";
static const char *NS_AUTH = "auth";

static uint8_t g_salt[16];
static uint8_t g_hash[32];
static SemaphoreHandle_t g_lock = nullptr;  // handlers run in the AsyncTCP task

static void hashPassword(const uint8_t salt[16], const char *pass, uint8_t out[32]) {
  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, 0);
  mbedtls_sha256_update(&ctx, salt, 16);
  mbedtls_sha256_update(&ctx, (const uint8_t *)pass, strlen(pass));
  mbedtls_sha256_finish(&ctx, out);
  mbedtls_sha256_free(&ctx);
}

static bool equalConstTime(const uint8_t *a, const uint8_t *b, size_t n) {
  uint8_t d = 0;
  for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i];
  return d == 0;
}

void auth::begin() {
  g_lock = xSemaphoreCreateMutex();
  Preferences p;
  bool stored = false;
  if (p.begin(NS_AUTH, false)) {
    stored = p.isKey("salt") && p.isKey("hash") && p.getBytes("salt", g_salt, sizeof(g_salt)) == sizeof(g_salt) &&
             p.getBytes("hash", g_hash, sizeof(g_hash)) == sizeof(g_hash);
    p.end();
  }
  if (!stored) {
    esp_fill_random(g_salt, sizeof(g_salt));
    hashPassword(g_salt, SECRET_WEB_PASS, g_hash);
  }
  LOGI(TAG, "web password: %s", stored ? "set in UI" : "from secrets.h");
}

bool auth::check(AsyncWebServerRequest *req) {
  const AsyncWebHeader *h = req->getHeader("Authorization");
  if (!h) return false;
  const String &v = h->value();
  if (!v.startsWith("Basic ")) return false;

  unsigned char decoded[128];
  size_t len = 0;
  const String b64 = v.substring(6);
  if (mbedtls_base64_decode(decoded, sizeof(decoded) - 1, &len, (const unsigned char *)b64.c_str(), b64.length()) != 0) {
    return false;
  }
  decoded[len] = '\0';
  char *colon = strchr((char *)decoded, ':');
  if (!colon) return false;
  *colon = '\0';
  const char *user = (const char *)decoded;
  const char *pass = colon + 1;

  uint8_t salt[16], expected[32], got[32];
  xSemaphoreTake(g_lock, portMAX_DELAY);
  memcpy(salt, g_salt, sizeof(salt));
  memcpy(expected, g_hash, sizeof(expected));
  xSemaphoreGive(g_lock);

  hashPassword(salt, pass, got);
  // User name is case-insensitive: phone keyboards auto-capitalise the first letter.
  const bool userOk = strcasecmp(user, USER) == 0;
  const bool ok = userOk && equalConstTime(got, expected, sizeof(got));
  if (!ok) LOGW(TAG, "login failed: %s, password length %u", userOk ? "wrong password" : "unknown user", (unsigned)strlen(pass));
  memset(decoded, 0, sizeof(decoded));
  return ok;
}

bool auth::require(AsyncWebServerRequest *req) {
  if (check(req)) return true;
  req->requestAuthentication(AsyncAuthType::AUTH_BASIC, "CO2 monitor");
  return false;
}

bool auth::setPassword(const char *pass) {
  uint8_t salt[16], hash[32];
  esp_fill_random(salt, sizeof(salt));
  hashPassword(salt, pass, hash);

  Preferences p;
  if (!p.begin(NS_AUTH, false)) return false;
  const bool ok = p.putBytes("salt", salt, sizeof(salt)) == sizeof(salt) && p.putBytes("hash", hash, sizeof(hash)) == sizeof(hash);
  p.end();
  if (!ok) return false;

  xSemaphoreTake(g_lock, portMAX_DELAY);
  memcpy(g_salt, salt, sizeof(salt));
  memcpy(g_hash, hash, sizeof(hash));
  xSemaphoreGive(g_lock);
  LOGI(TAG, "web password changed");
  return true;
}
