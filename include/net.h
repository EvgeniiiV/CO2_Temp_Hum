#pragma once

// Wi-Fi (station + setup portal), mDNS, NTP and OTA.
//
// Station credentials are stored in NVS; secrets.h values are used only when NVS is empty.
// The setup portal (open AP "CO2-Setup-XXXX" + captive DNS) starts when:
//   - there are no credentials,
//   - the first connection after boot fails 3 times (likely a wrong password),
//   - the BOOT button is held for 3 s.
// A failure-triggered portal closes after PORTAL_TIMEOUT and the station retries,
// so a router outage at boot doesn't leave the device stuck in portal mode.

#include <stdint.h>

namespace net {

enum class State : uint8_t { Connecting, Connected, Lost, Portal };

void begin(const char *hostname, const char *tz);
void loop();
// Reboot into the setup portal (BOOT button).
void requestPortal();

State state();
const char *stateName();
bool connected();
int rssi();
// true once the clock has been set by NTP at least once since boot
bool timeValid();
const char *hostname();

}  // namespace net
