#include "i2c_recovery.h"

#include <Arduino.h>

static constexpr uint32_t HALF_PERIOD_US = 5;  // ~100 kHz

I2cLineState i2cRecoverBus(TwoWire &wire, int sda, int scl, uint32_t freqHz) {
  wire.end();

  pinMode(sda, INPUT_PULLUP);
  pinMode(scl, INPUT_PULLUP);
  delayMicroseconds(20);
  const I2cLineState before{digitalRead(sda) == HIGH, digitalRead(scl) == HIGH};

  // Clock out whatever byte the slave thinks it is sending.
  pinMode(scl, OUTPUT_OPEN_DRAIN);
  digitalWrite(scl, HIGH);
  for (int i = 0; i < 9 && digitalRead(sda) == LOW; i++) {
    digitalWrite(scl, LOW);
    delayMicroseconds(HALF_PERIOD_US);
    digitalWrite(scl, HIGH);
    delayMicroseconds(HALF_PERIOD_US);
  }

  // STOP condition: SDA low -> high while SCL is high.
  pinMode(sda, OUTPUT_OPEN_DRAIN);
  digitalWrite(sda, LOW);
  delayMicroseconds(HALF_PERIOD_US);
  digitalWrite(scl, HIGH);
  delayMicroseconds(HALF_PERIOD_US);
  digitalWrite(sda, HIGH);
  delayMicroseconds(HALF_PERIOD_US);

  pinMode(sda, INPUT);
  pinMode(scl, INPUT);
  wire.begin(sda, scl, freqHz);
  wire.setTimeOut(50);
  return before;
}
