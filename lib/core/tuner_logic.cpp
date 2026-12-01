#include "tuner_logic.h"

namespace shantyman {

TunerRange tunerRange(Band b) {
  switch (b) {
    case Band::AM: return {520, 1710, 10, false};    // a little past the dial's ends
    case Band::SW: return {9300, 15500, 5, false};   // the 31, 25 and 19 m broadcast bands
    case Band::FM: default: return {8750, 10800, 10, true};  // 87.5–108.0 MHz, 100 kHz steps
  }
}

uint16_t tunerUnits(Band b, uint32_t khz) {
  TunerRange r = tunerRange(b);
  uint32_t u = r.fm ? (khz + 5) / 10 : khz;
  if (u < r.from) u = r.from;
  if (u > r.to) u = r.to;
  return (uint16_t)u;
}

uint32_t tunerKhz(Band b, uint16_t units) { return tunerRange(b).fm ? (uint32_t)units * 10 : units; }

RadioPath radioPath(bool fitted, bool bandUsesReceiver, bool internetUp) {
  if (!fitted) return RadioPath::Stream;
  return bandUsesReceiver || !internetUp ? RadioPath::Receiver : RadioPath::Stream;
}

bool tunerOnStation(Band b, uint8_t rssi, uint8_t snr) {
  switch (b) {
    case Band::FM: return rssi >= 20 && snr >= 8;
    case Band::AM: return rssi >= 25 && snr >= 6;
    case Band::SW: default: return rssi >= 15 && snr >= 5;
  }
}

int tunerBars(Band b, uint8_t rssi, uint8_t snr) {
  if (!tunerOnStation(b, rssi, snr)) return snr >= 3 ? 1 : 0;
  int base = b == Band::FM ? 20 : b == Band::AM ? 25 : 15;
  int bars = 2 + (rssi >= base + 12) + (rssi >= base + 24 && snr >= 15);
  return bars > 4 ? 4 : bars;
}

std::string cleanRds(const char* s, size_t max) {
  std::string out;
  if (!s) return out;
  bool space = false;
  for (const char* p = s; *p && out.size() < max; p++) {
    unsigned char c = (unsigned char)*p;
    if (c < 0x20 || c > 0x7e || c == '"' || c == '<' || c == '\\') c = ' ';
    if (c == ' ') { space = !out.empty(); continue; }
    if (space && out.size() + 1 < max) out += ' ';
    space = false;
    out += (char)c;
  }
  return out;
}

}  // namespace shantyman
