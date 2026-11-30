#pragma once
// Radio bands on the original dial. All frequencies are integer kHz (FM 101.1 MHz = 101100).
#include <stdint.h>

namespace shantyman {

enum class Band : uint8_t { AM = 0, SW = 1, FM = 2 };
constexpr int BAND_COUNT = 3;

struct BandInfo {
  const char* name;
  uint32_t minKhz;
  uint32_t maxKhz;
  uint32_t stepKhz;  // one tuning-knob detent
  uint32_t snapKhz;  // how close the dial must be to lock onto a station
};

// AM = bottom scale "Standard Broadcast" 55-170 (x10 kHz).
// SW = top scale "Short Wave" 9.3-15.5 Mc.
// FM = not printed; sweeps the whole dial.
constexpr BandInfo BANDS[BAND_COUNT] = {
    {"AM", 550, 1700, 10, 5},
    {"SW", 9300, 15500, 5, 5},
    {"FM", 88000, 108000, 100, 100},
};

inline const BandInfo& bandInfo(Band b) { return BANDS[static_cast<int>(b)]; }

inline uint32_t clampToBand(Band b, long khz) {
  const BandInfo& i = bandInfo(b);
  if (khz < (long)i.minKhz) return i.minKhz;
  if (khz > (long)i.maxKhz) return i.maxKhz;
  return (uint32_t)khz;
}

inline bool bandFromName(const char* s, Band& out) {
  if (!s) return false;
  for (int i = 0; i < BAND_COUNT; i++) {
    const char* n = BANDS[i].name;
    if (s[0] == n[0] && s[1] == n[1] && s[2] == '\0') {
      out = static_cast<Band>(i);
      return true;
    }
  }
  return false;
}

}  // namespace shantyman
