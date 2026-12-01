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

}  // namespace shantyman
