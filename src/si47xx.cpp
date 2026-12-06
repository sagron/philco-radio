#include "si47xx.h"

#include <Arduino.h>
#include <Wire.h>

namespace si47xx {

bool command(uint8_t addr, const uint8_t* c, size_t n, uint8_t* resp, size_t rn) {
  Wire.beginTransmission(addr);
  Wire.write(c, n);
  if (Wire.endTransmission() != 0) return false;
  uint32_t t0 = millis();
  do {
    delay(2);
    size_t want = rn ? rn : 1;
    if (Wire.requestFrom(addr, (uint8_t)want) != want) continue;
    uint8_t st = Wire.read();
    if (st & 0x80) {  // CTS
      if (resp) {
        resp[0] = st;
        for (size_t i = 1; i < rn; i++) resp[i] = Wire.read();
      }
      while (Wire.available()) Wire.read();
      return true;
    }
    while (Wire.available()) Wire.read();
  } while (millis() - t0 < 600);
  return false;
}

bool setProperty(uint8_t addr, uint16_t prop, uint16_t value) {
  uint8_t c[] = {0x12, 0x00, (uint8_t)(prop >> 8), (uint8_t)(prop & 0xFF), (uint8_t)(value >> 8), (uint8_t)(value & 0xFF)};
  return command(addr, c, sizeof c);
}

}  // namespace si47xx
