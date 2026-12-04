#include "ds18b20_parse.h"

namespace ds18b20 {

const char *resultName(Result r) {
  switch (r) {
    case Result::Ok: return "ok";
    case Result::NoDevice: return "no answer";
    case Result::CrcError: return "CRC error";
    case Result::BadFormat: return "bad data";
    case Result::PowerOnReset: return "probe power-on reset";
    case Result::OutOfRange: return "out of range";
  }
  return "?";
}

uint8_t crc8(const uint8_t *data, size_t len) {
  uint8_t crc = 0;
  while (len--) {
    uint8_t b = *data++;
    for (uint8_t i = 0; i < 8; i++) {
      const uint8_t mix = (crc ^ b) & 0x01;
      crc >>= 1;
      if (mix) crc ^= 0x8C;
      b >>= 1;
    }
  }
  return crc;
}

bool romCrcValid(const uint8_t rom[8]) {
  bool allZero = true;
  for (uint8_t i = 0; i < 8; i++) allZero = allZero && rom[i] == 0;
  return !allZero && crc8(rom, 7) == rom[7];
}

uint64_t romToU64(const uint8_t rom[8]) {
  uint64_t v = 0;
  for (uint8_t i = 0; i < 8; i++) v = (v << 8) | rom[i];
  return v;
}

void u64ToRom(uint64_t v, uint8_t rom[8]) {
  for (int i = 7; i >= 0; i--) {
    rom[i] = (uint8_t)(v & 0xFF);
    v >>= 8;
  }
}

bool validResolution(int32_t bits) { return bits >= 9 && bits <= 12; }

uint8_t configByte(uint8_t bits) { return (uint8_t)(((bits - 9) << 5) | 0x1F); }

uint32_t conversionTimeMs(uint8_t bits) {
  switch (bits) {
    case 9: return 94;
    case 10: return 188;
    case 11: return 375;
    default: return 750;
  }
}

Result parseScratchpad(const uint8_t sp[9], bool firstSample, int16_t &rawX16) {
  bool allFF = true;
  for (uint8_t i = 0; i < 9; i++) allFF = allFF && sp[i] == 0xFF;
  if (allFF) return Result::NoDevice;
  if (crc8(sp, 8) != sp[8]) return Result::CrcError;
  // Configuration register: bit 7 = 0, bits 4..0 = 1 (an all-zero frame has a valid CRC).
  if ((sp[4] & 0x9F) != 0x1F) return Result::BadFormat;
  if (sp[2] != MARKER_TH || sp[3] != MARKER_TL) return Result::PowerOnReset;

  int16_t raw = (int16_t)((uint16_t)sp[1] << 8 | sp[0]);
  const uint8_t bits = (uint8_t)(9 + ((sp[4] >> 5) & 0x03));
  raw = (int16_t)(raw & ~((1 << (12 - bits)) - 1));  // low bits are undefined below 12 bit

  if (raw == RAW_POWER_ON && firstSample) return Result::PowerOnReset;
  if (raw < RAW_MIN || raw > RAW_MAX) return Result::OutOfRange;
  rawX16 = raw;
  return Result::Ok;
}

}  // namespace ds18b20
