// DS18B20 data: CRC, ROM codes, scratchpad validation (+85 C power-on value, "no device"
// frames that DallasTemperature reports as -127 C, out-of-range values).

#include <string.h>
#include <unity.h>

#include <initializer_list>

#include "ds18b20_parse.h"

using namespace ds18b20;

void setUp() {}
void tearDown() {}

// A valid scratchpad as our driver leaves it: marker in TH/TL, given resolution.
static void makeSp(uint8_t sp[9], int16_t raw, uint8_t bits = 12) {
  sp[0] = (uint8_t)(raw & 0xFF);
  sp[1] = (uint8_t)((uint16_t)raw >> 8);
  sp[2] = MARKER_TH;
  sp[3] = MARKER_TL;
  sp[4] = configByte(bits);
  sp[5] = 0xFF;
  sp[6] = 0x0C;
  sp[7] = 0x10;
  sp[8] = crc8(sp, 8);
}

static void test_crc8_reference_vector() {
  // Maxim application note 27 example ROM: family 0x02, serial 0x0000_0001_B81C -> CRC 0xA2
  const uint8_t rom[8] = {0x02, 0x1C, 0xB8, 0x01, 0x00, 0x00, 0x00, 0xA2};
  TEST_ASSERT_EQUAL_HEX8(0xA2, crc8(rom, 7));
  TEST_ASSERT_TRUE(romCrcValid(rom));
  TEST_ASSERT_EQUAL_HEX8(0, crc8(rom, 8));  // CRC over data + CRC is zero
}

static void test_real_probe_roms() {
  // the two probes of this device, as shown in the web UI
  for (uint64_t id : {0x28faffd6a1230676ULL, 0x284beae7a123062fULL}) {
    uint8_t rom[8];
    u64ToRom(id, rom);
    TEST_ASSERT_EQUAL_HEX8(FAMILY_DS18B20, rom[0]);
    TEST_ASSERT_TRUE(romCrcValid(rom));
    TEST_ASSERT_TRUE(romToU64(rom) == id);
  }
  const uint8_t zeros[8] = {};
  TEST_ASSERT_FALSE(romCrcValid(zeros));  // CRC of zeros is zero, but that is a stuck line
  uint8_t bad[8];
  u64ToRom(0x28faffd6a1230677ULL, bad);
  TEST_ASSERT_FALSE(romCrcValid(bad));
}

static void test_valid_temperatures() {
  uint8_t sp[9];
  int16_t raw = 0;
  makeSp(sp, 0x0191);  // +25.0625 C (datasheet table)
  TEST_ASSERT_EQUAL(Result::Ok, parseScratchpad(sp, true, raw));
  TEST_ASSERT_EQUAL_INT16(0x0191, raw);
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, 25.0625f, rawToC(raw));

  makeSp(sp, (int16_t)0xFF5E);  // -10.125 C
  TEST_ASSERT_EQUAL(Result::Ok, parseScratchpad(sp, false, raw));
  TEST_ASSERT_FLOAT_WITHIN(1e-6f, -10.125f, rawToC(raw));

  makeSp(sp, (int16_t)0xFC90);  // -55 C, lower limit
  TEST_ASSERT_EQUAL(Result::Ok, parseScratchpad(sp, false, raw));
  makeSp(sp, 0x07D0);  // +125 C, upper limit
  TEST_ASSERT_EQUAL(Result::Ok, parseScratchpad(sp, false, raw));
}

static void test_low_resolution_clears_undefined_bits() {
  uint8_t sp[9];
  int16_t raw = 0;
  makeSp(sp, 0x0197, 9);  // 9 bit: the lowest 3 bits are undefined
  TEST_ASSERT_EQUAL(Result::Ok, parseScratchpad(sp, false, raw));
  TEST_ASSERT_EQUAL_INT16(0x0190, raw);  // 25.0 C
}

static void test_power_on_85() {
  uint8_t sp[9];
  int16_t raw = 0;
  makeSp(sp, RAW_POWER_ON);
  TEST_ASSERT_EQUAL(Result::PowerOnReset, parseScratchpad(sp, true, raw));  // first sample: discard
  TEST_ASSERT_EQUAL(Result::Ok, parseScratchpad(sp, false, raw));           // later: a real 85 C
  TEST_ASSERT_EQUAL_INT16(RAW_POWER_ON, raw);

  // probe lost power since it was configured: TH/TL are back to the EEPROM values
  makeSp(sp, 0x0191);
  sp[2] = 0x4B;
  sp[3] = 0x46;
  sp[8] = crc8(sp, 8);
  TEST_ASSERT_EQUAL(Result::PowerOnReset, parseScratchpad(sp, false, raw));
}

static void test_bad_frames() {
  uint8_t sp[9];
  int16_t raw = 1234;

  memset(sp, 0xFF, sizeof(sp));  // nobody answered: DallasTemperature would report -127 C
  TEST_ASSERT_EQUAL(Result::NoDevice, parseScratchpad(sp, false, raw));

  memset(sp, 0x00, sizeof(sp));  // line stuck low: CRC of zeros is valid
  TEST_ASSERT_EQUAL(Result::BadFormat, parseScratchpad(sp, false, raw));

  makeSp(sp, 0x0191);
  sp[0] ^= 0x01;  // one bit flipped on the wire
  TEST_ASSERT_EQUAL(Result::CrcError, parseScratchpad(sp, false, raw));

  makeSp(sp, 126 * 16);
  TEST_ASSERT_EQUAL(Result::OutOfRange, parseScratchpad(sp, false, raw));
  makeSp(sp, -56 * 16);
  TEST_ASSERT_EQUAL(Result::OutOfRange, parseScratchpad(sp, false, raw));

  TEST_ASSERT_EQUAL_INT16(1234, raw);  // untouched on errors
}

static void test_resolution_helpers() {
  TEST_ASSERT_FALSE(validResolution(8));
  TEST_ASSERT_TRUE(validResolution(9));
  TEST_ASSERT_TRUE(validResolution(12));
  TEST_ASSERT_FALSE(validResolution(13));
  TEST_ASSERT_EQUAL_HEX8(0x1F, configByte(9));
  TEST_ASSERT_EQUAL_HEX8(0x7F, configByte(12));
  TEST_ASSERT_EQUAL_UINT32(94, conversionTimeMs(9));
  TEST_ASSERT_EQUAL_UINT32(750, conversionTimeMs(12));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_crc8_reference_vector);
  RUN_TEST(test_real_probe_roms);
  RUN_TEST(test_valid_temperatures);
  RUN_TEST(test_low_resolution_clears_undefined_bits);
  RUN_TEST(test_power_on_85);
  RUN_TEST(test_bad_frames);
  RUN_TEST(test_resolution_helpers);
  return UNITY_END();
}
