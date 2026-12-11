#include "net.h"

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <DNSServer.h>
#include <ESPAsyncWebServer.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <time.h>

#include "config.h"
#include "history.h"
#include "log.h"
#include "portal_html.h"
#include "secrets_select.h"

static const char *TAG = "net";

// ---- timing ----
static constexpr uint32_t CONNECT_TIMEOUT_MS = 20000;       // one association attempt
static constexpr uint8_t FIRST_CONNECT_ATTEMPTS = 3;        // before falling back to the portal
static constexpr uint32_t RECONNECT_PERIOD_MS = 15000;      // while the link is lost
static constexpr uint32_t OFFLINE_REBOOT_MS = 30UL * 60UL * 1000UL;  // network watchdog
static constexpr uint32_t PORTAL_TIMEOUT_MS = 5UL * 60UL * 1000UL;   // failure-triggered portal only
static constexpr uint32_t MIN_VALID_EPOCH = 1700000000;     // 2023-11, anything earlier = not set

static const char *NS_WIFI = "wifi";

static char g_host[33] = DEFAULT_HOSTNAME;
static char g_tz[64] = DEFAULT_TZ;
static String g_ssid, g_pass;

static net::State g_state = net::State::Connecting;
static uint32_t g_stateSince = 0;
static uint8_t g_attempts = 0;
static bool g_everConnected = false;
static bool g_servicesStarted = false;
static volatile bool g_timeSynced = false;

// portal
static DNSServer *g_dns = nullptr;
static AsyncWebServer *g_portalServer = nullptr;
static bool g_portalTimed = false;  // close automatically (failure-triggered)
static uint32_t g_restartAt = 0;

// ------------------------------------------------------------------ helpers

static void setState(net::State s) {
  g_state = s;
  g_stateSince = millis();
}

static bool loadCredentials() {
  Preferences p;
  if (p.begin(NS_WIFI, false)) {
    // isKey() first: getString() on a missing key logs a core error
    if (p.isKey("ssid")) g_ssid = p.getString("ssid", "");
    if (p.isKey("pass")) g_pass = p.getString("pass", "");
    p.end();
  }
  if (g_ssid.length()) {
    LOGI(TAG, "credentials from NVS (SSID '%s')", g_ssid.c_str());
    return true;
  }
  if (strlen(SECRET_WIFI_SSID)) {
    g_ssid = SECRET_WIFI_SSID;
    g_pass = SECRET_WIFI_PASS;
    LOGI(TAG, "credentials from secrets.h (SSID '%s')", g_ssid.c_str());
    return true;
  }
  return false;
}

static bool saveCredentials(const String &ssid, const String &pass) {
  Preferences p;
  if (!p.begin(NS_WIFI, false)) return false;
  const bool ok = p.putString("ssid", ssid) == ssid.length() && p.putString("pass", pass) == pass.length();
  p.end();
  return ok;
}

static void startConnect() {
  LOGI(TAG, "connecting to '%s' (attempt %u)", g_ssid.c_str(), g_attempts + 1);
  WiFi.disconnect(false, false);
  WiFi.begin(g_ssid.c_str(), g_pass.c_str());
  setState(net::State::Connecting);
}

static void onTimeSync(struct timeval *) {
  g_timeSynced = true;  // logged from loop() (callback runs in the SNTP task)
}

static void startServices() {
  // NTP: configTzTime keeps re-syncing periodically by itself (default 1 h).
  sntp_set_time_sync_notification_cb(onTimeSync);
  configTzTime(g_tz, NTP_SERVER_1, NTP_SERVER_2);

  if (MDNS.begin(g_host)) {
    MDNS.addService("http", "tcp", 80);
    MDNS.enableArduino(3232, true);  // advertise OTA (password protected)
    LOGI(TAG, "mDNS: http://%s.local", g_host);
  } else {
    LOGE(TAG, "mDNS start failed");
  }

  ArduinoOTA.setHostname(g_host);
  ArduinoOTA.setPassword(SECRET_OTA_PASS);
  ArduinoOTA.setMdnsEnabled(false);  // we run mDNS ourselves
  ArduinoOTA.onStart([]() {
    history::flush();  // save unsaved history before the update reboots us
    const bool fs = ArduinoOTA.getCommand() == U_SPIFFS;
    LOGW(TAG, "OTA start (%s)", fs ? "filesystem" : "firmware");
    if (fs) LittleFS.end();
  });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    feedLoopWDT();  // the transfer runs inside ArduinoOTA.handle()
    static uint8_t lastPct = 255;
    const uint8_t pct = total ? (uint8_t)(done * 100ULL / total) : 0;
    if (pct / 10 != lastPct / 10) {
      lastPct = pct;
      LOGI(TAG, "OTA %u%%", pct);
    }
  });
  ArduinoOTA.onEnd([]() { LOGW(TAG, "OTA done, rebooting"); });
  ArduinoOTA.onError([](ota_error_t e) { LOGE(TAG, "OTA error %u", (unsigned)e); });
  ArduinoOTA.begin();
  g_servicesStarted = true;
}

static void onConnected() {
  LOGI(TAG, "connected: IP %s, RSSI %d dBm, channel %d", WiFi.localIP().toString().c_str(), (int)WiFi.RSSI(),
       (int)WiFi.channel());
  g_attempts = 0;
  g_everConnected = true;
  setState(net::State::Connected);
  if (!g_servicesStarted) {
    startServices();
  } else {
    // re-announce after a reconnect (the IP may have changed)
    MDNS.end();
    if (MDNS.begin(g_host)) {
      MDNS.addService("http", "tcp", 80);
      MDNS.enableArduino(3232, true);
    }
  }
}

// ------------------------------------------------------------------ portal

static String htmlEscape(const String &s) {
  String o;
  o.reserve(s.length() + 8);
  for (char c : s) {
    switch (c) {
      case '&': o += F("&amp;"); break;
      case '<': o += F("&lt;"); break;
      case '>': o += F("&gt;"); break;
      case '"': o += F("&quot;"); break;
      case '\'': o += F("&#39;"); break;
      default: o += c;
    }
  }
  return o;
}

static String networksHtml() {
  const int16_t n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return F("<li><small>Поиск сетей...</small></li>");
  if (n <= 0) return F("<li><small>Сети не найдены</small></li>");
  String out;
  for (int i = 0; i < n && i < 20; i++) {
    const String ssid = WiFi.SSID(i);
    if (!ssid.length()) continue;
    const String e = htmlEscape(ssid);
    out += "<li data-ssid=\"" + e + "\"><span>" + e + "</span><small>" + String(WiFi.RSSI(i)) + " dBm" +
           (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? ", открытая" : "") + "</small></li>";
  }
  return out;
}

static void handlePortalRoot(AsyncWebServerRequest *req) {
  if (req->hasParam("rescan") && WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
    WiFi.scanDelete();
    WiFi.scanNetworks(true);
  }
  String page;
  page.reserve(4096);
  page += FPSTR(PORTAL_HEAD);
  page += networksHtml();
  page += FPSTR(PORTAL_TAIL);
  req->send(200, "text/html; charset=utf-8", page);
}

static void handlePortalSave(AsyncWebServerRequest *req) {
  const AsyncWebParameter *ps = req->getParam("ssid", true);
  const AsyncWebParameter *pp = req->getParam("pass", true);
  const String ssid = ps ? ps->value() : String();
  const String pass = pp ? pp->value() : String();
  if (ssid.isEmpty() || ssid.length() > 32 || pass.length() > 64 || (pass.length() && pass.length() < 8)) {
    req->send(400, "text/plain; charset=utf-8", "Неверные данные: SSID 1-32 символа, пароль пустой или 8-64 символа");
    return;
  }
  if (!saveCredentials(ssid, pass)) {
    req->send(500, "text/plain; charset=utf-8", "Ошибка записи в NVS");
    return;
  }
  LOGI(TAG, "portal: saved SSID '%s', restarting", ssid.c_str());
  req->send(200, "text/html; charset=utf-8", FPSTR(PORTAL_SAVED));
  g_restartAt = millis() + 1500;  // let the response go out first
}

static void stopPortal() {
  if (g_portalServer) {
    g_portalServer->end();
    delete g_portalServer;
    g_portalServer = nullptr;
  }
  if (g_dns) {
    g_dns->stop();
    delete g_dns;
    g_dns = nullptr;
  }
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  LOGI(TAG, "portal closed");
}

// Survives a software reset (not power loss): asks the next boot to open the portal.
RTC_NOINIT_ATTR static uint32_t g_portalRequest;
static constexpr uint32_t PORTAL_REQUEST_MAGIC = 0xC02F0A11;
// Set before the offline-watchdog reboot: the stored network did work, the router is just
// down, so keep retrying it instead of opening the setup portal after a few attempts.
RTC_NOINIT_ATTR static uint32_t g_offlineReboot;
static constexpr uint32_t OFFLINE_REBOOT_MAGIC = 0xC02F0FF1;

static void startPortal(const char *reason) {
  if (g_state == net::State::Portal) return;
  char apName[24];
  const uint64_t mac = ESP.getEfuseMac();
  snprintf(apName, sizeof(apName), "CO2-Setup-%04X", (unsigned)((mac >> 32) & 0xFFFF));

  WiFi.disconnect(false, false);
  WiFi.mode(WIFI_AP_STA);  // STA part is needed for scanning
  WiFi.softAP(apName);
  delay(100);
  const IPAddress ip = WiFi.softAPIP();

  g_dns = new DNSServer();
  g_dns->setErrorReplyCode(DNSReplyCode::NoError);
  g_dns->start(53, "*", ip);

  g_portalServer = new AsyncWebServer(80);
  g_portalServer->on("/", HTTP_GET, handlePortalRoot);
  g_portalServer->on("/save", HTTP_POST, handlePortalSave);
  // Any other URL (OS captive-portal probes included) -> the setup page.
  g_portalServer->onNotFound([ip](AsyncWebServerRequest *req) { req->redirect("http://" + ip.toString() + "/"); });
  g_portalServer->begin();

  WiFi.scanNetworks(true);
  g_portalTimed = g_ssid.length() > 0;  // with a stored network, never get stuck in the portal
  setState(net::State::Portal);
  LOGW(TAG, "portal started (%s): connect to Wi-Fi '%s', open http://%s", reason, apName, ip.toString().c_str());
}

// ------------------------------------------------------------------ public

void net::begin(const char *host, const char *tz) {
  strlcpy(g_host, host, sizeof(g_host));
  strlcpy(g_tz, tz, sizeof(g_tz));
  // Time zone is needed for localtime() even before the first sync.
  setenv("TZ", g_tz, 1);
  tzset();

  WiFi.persistent(false);  // credentials are kept in our own NVS namespace
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(g_host);
  WiFi.setAutoReconnect(false);  // reconnects are driven by loop() for predictable timing
  WiFi.setSleep(false);          // mains powered: lower latency for the web UI

  const bool requested = g_portalRequest == PORTAL_REQUEST_MAGIC;
  g_portalRequest = 0;
  if (g_offlineReboot == OFFLINE_REBOOT_MAGIC) {
    g_everConnected = true;  // no portal fallback, see g_offlineReboot
    LOGW(TAG, "restarted by the offline watchdog, waiting for the stored network");
  }
  g_offlineReboot = 0;
  const bool haveCreds = loadCredentials();
  if (!haveCreds || requested) {
    startPortal(haveCreds ? "button" : "no credentials");
    return;
  }
  startConnect();
}

void net::requestPortal() {
  // Port 80 may be owned by the main web server, so open the portal from a clean boot.
  LOGW(TAG, "portal requested, rebooting into setup mode");
  g_portalRequest = PORTAL_REQUEST_MAGIC;
  delay(100);
  ESP.restart();
}

void net::loop() {
  const uint32_t now = millis();

  if (g_restartAt && (int32_t)(now - g_restartAt) >= 0) {
    ESP.restart();
  }

  if (g_timeSynced) {
    g_timeSynced = false;
    static bool first = true;
    time_t t = time(nullptr);
    struct tm lt;
    localtime_r(&t, &lt);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S %Z", &lt);
    if (first) LOGI(TAG, "NTP time set: %s", buf); else LOGD(TAG, "NTP re-sync: %s", buf);
    first = false;
  }

  switch (g_state) {
    case State::Portal:
      if (g_dns) g_dns->processNextRequest();
      if (g_portalTimed && now - g_stateSince > PORTAL_TIMEOUT_MS) {
        LOGI(TAG, "portal timeout, retrying stored network");
        stopPortal();
        g_attempts = 0;
        startConnect();
      }
      break;

    case State::Connecting:
      if (WiFi.status() == WL_CONNECTED) {
        onConnected();
      } else if (now - g_stateSince > CONNECT_TIMEOUT_MS) {
        g_attempts++;
        LOGW(TAG, "connect timeout (status %d)", (int)WiFi.status());
        if (!g_everConnected && g_attempts >= FIRST_CONNECT_ATTEMPTS) {
          startPortal("connection failed");
        } else {
          startConnect();
        }
      }
      break;

    case State::Connected:
      if (WiFi.status() != WL_CONNECTED) {
        LOGW(TAG, "link lost (status %d)", (int)WiFi.status());
        setState(State::Lost);
        WiFi.disconnect(false, false);
        WiFi.begin(g_ssid.c_str(), g_pass.c_str());
      } else {
        ArduinoOTA.handle();
      }
      break;

    case State::Lost: {
      static uint32_t lastTry = 0;
      if (WiFi.status() == WL_CONNECTED) {
        LOGI(TAG, "link restored after %lu s", (unsigned long)((now - g_stateSince) / 1000));
        onConnected();
      } else if (now - g_stateSince > OFFLINE_REBOOT_MS) {
        LOGE(TAG, "offline for %lu min, rebooting", (unsigned long)(OFFLINE_REBOOT_MS / 60000));
        history::flush();
        g_offlineReboot = OFFLINE_REBOOT_MAGIC;
        delay(100);
        ESP.restart();
      } else if (now - lastTry > RECONNECT_PERIOD_MS) {
        lastTry = now;
        LOGI(TAG, "reconnecting...");
        WiFi.disconnect(false, false);
        WiFi.begin(g_ssid.c_str(), g_pass.c_str());
      }
      break;
    }
  }
}

net::State net::state() { return g_state; }

const char *net::stateName() {
  switch (g_state) {
    case State::Connecting: return "connecting";
    case State::Connected: return "connected";
    case State::Lost: return "lost";
    case State::Portal: return "portal";
  }
  return "?";
}

bool net::connected() { return g_state == State::Connected; }
int net::rssi() { return connected() ? WiFi.RSSI() : 0; }
bool net::timeValid() { return time(nullptr) > (time_t)MIN_VALID_EPOCH; }
const char *net::hostname() { return g_host; }
