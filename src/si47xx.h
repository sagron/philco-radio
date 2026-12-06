#pragma once
// A raw command to an Si47xx receiver on the I2C bus (AN332): send it, wait for clear-to-send, read
// the response. For what the SI4735 library doesn't do (the weather band), and for the second,
// watching receiver (src/wxwatch.cpp). VERIFY on the bench with an Si4743.
#include <stddef.h>
#include <stdint.h>

namespace si47xx {
bool command(uint8_t addr, const uint8_t* c, size_t n, uint8_t* resp = nullptr, size_t rn = 0);
bool setProperty(uint8_t addr, uint16_t prop, uint16_t value);
// Parts with the NOAA weather band, by GET_REV's part number.
inline bool weatherBandPart(uint8_t pn) { return pn == 36 || pn == 37 || pn == 38 || pn == 39 || pn == 42 || pn == 43 || pn == 7; }
}  // namespace si47xx
