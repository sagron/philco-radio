#include "led_layout.h"

namespace shantyman {

uint16_t LedLayout::total() const {
  uint16_t t = 0;
  for (int z = 0; z < LED_ZONES; z++) t += n[z];
  return t;
}

uint16_t LedLayout::start(int zone) const {
  uint16_t s = 0;
  for (int z = 0; z < zone && z < LED_ZONES; z++) s += n[z];
  return s;
}

uint16_t LedLayout::phys(uint16_t i) const {
  int z = 0;
  uint16_t s = 0;
  while (z < LED_ZONES && i >= s + n[z]) s += n[z++];
  if (z >= LED_ZONES) return i;
  uint16_t off = i - s;
  if (rev >> z & 1) off = n[z] - 1 - off;
  return s + off;
}

uint16_t LedLayout::chainLength(int c) const {
  uint16_t t = 0;
  for (int z = 0; z < LED_ZONES; z++) if ((z < LED_FIXED ? 0 : chain[z]) == c) t += n[z];
  return t;
}

bool LedLayout::place(uint16_t i, uint8_t& c, uint16_t& pos) const {
  int z = 0;
  uint16_t s = 0;
  while (z < LED_ZONES && i >= s + n[z]) s += n[z++];
  if (z >= LED_ZONES) return false;
  uint16_t off = i - s;
  if (rev >> z & 1) off = n[z] - 1 - off;
  c = z < LED_FIXED ? 0 : chain[z];
  pos = off;
  for (int y = 0; y < z; y++) if ((y < LED_FIXED ? 0 : chain[y]) == c) pos += n[y];
  return true;
}

}  // namespace shantyman
