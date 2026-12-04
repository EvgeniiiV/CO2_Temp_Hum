#pragma once

// DS18B20 protocol helpers without Arduino dependencies (unit-testable natively).

#include <stddef.h>
#include <stdint.h>

namespace ds18b20 {

constexpr uint8_t FAMILY_DS18B20 = 0x28;

// ROM commands / function commands
constexpr uint8_t CMD_CONVERT_T = 0x44;
constexpr uint8_t CMD_WRITE_SCRATCHPAD = 0x4E;
constexpr uint8_t CMD_READ_SCRATCHPAD = 0xBE;

// Written into the TH/TL bytes of the scratchpad (never copied to the probe's EEPROM).
// After a power-on reset the probe reloads TH/TL from EEPROM, so a missing marker means
// the probe lost power since it was configured: its register may hold the +85 C reset value
// and the resolution is back to the EEPROM default. The alarm function itself is not used.
constexpr uint8_t MARKER_TH = 0x5A;
constexpr uint8_t MARKER_TL = 0xA5;

constexpr int16_t RAW_POWER_ON = 0x0550;  // +85.0 C in 1/16 C
constexpr int16_t RAW_MIN = -55 * 16;
constexpr int16_t RAW_MAX = 125 * 16;

enum class Result : uint8_t {
  Ok,
  NoDevice,      // all bytes 0xFF: nobody answered
  CrcError,      // corrupted transfer
  BadFormat,     // CRC fine but reserved bits wrong (e.g. all zeros: line stuck low)
  PowerOnReset,  // probe was reset since configuration: discard, reconfigure, read again
  OutOfRange,    // outside the -55..+125 C range of the part
};

const char *resultName(Result r);

// Dallas/Maxim CRC-8 (polynomial x^8 + x^5 + x^4 + 1, reflected 0x8C).
uint8_t crc8(const uint8_t *data, size_t len);

// CRC ok and not all zeros. Family is checked separately.
bool romCrcValid(const uint8_t rom[8]);
uint64_t romToU64(const uint8_t rom[8]);  // rom[0] (family) in the most significant byte
void u64ToRom(uint64_t v, uint8_t rom[8]);

bool validResolution(int32_t bits);         // 9..12
uint8_t configByte(uint8_t bits);           // value of the configuration register
uint32_t conversionTimeMs(uint8_t bits);    // datasheet maximum: 94 / 188 / 375 / 750 ms

// Validate a 9-byte scratchpad. firstSample = first conversion since the probe was
// (re)configured: then +85.0 C is the power-on value, not a measurement.
// On Ok, rawX16 is the temperature in 1/16 C with undefined low bits cleared.
Result parseScratchpad(const uint8_t sp[9], bool firstSample, int16_t &rawX16);

inline float rawToC(int16_t rawX16) { return rawX16 / 16.0f; }

}  // namespace ds18b20
