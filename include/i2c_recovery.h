#pragma once

#include <Wire.h>

struct I2cLineState {
  bool sdaHigh;
  bool sclHigh;
};

// I2C bus recovery (NXP UM10204 section 3.1.16): release the driver, clock SCL up to
// 9 times until the slave releases SDA, generate a STOP, then restart the driver.
// Needed when a slave was reset / brown-out mid-transfer and keeps SDA low.
// Returns the line levels measured BEFORE recovery (for diagnostics).
I2cLineState i2cRecoverBus(TwoWire &wire, int sda, int scl, uint32_t freqHz);
