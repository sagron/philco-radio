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
  // Order of the zones along the strip.
  static const uint8_t FROM_LEFT[LED_ZONES] = {ZoneSw, ZoneAm, ZoneDrawer, ZoneBackLeft, ZoneBackTop, ZoneBackRight, ZoneFloor};
  static const uint8_t FROM_RIGHT[LED_ZONES] = {ZoneSw, ZoneAm, ZoneDrawer, ZoneBackRight, ZoneBackTop, ZoneBackLeft, ZoneFloor};
  const uint8_t* order = (rev & LED_BACK_FROM_RIGHT) ? FROM_RIGHT : FROM_LEFT;
  uint16_t p = 0;
  for (int k = 0; k < LED_ZONES && order[k] != z; k++) p += n[order[k]];
  return p + off;
}

}  // namespace shantyman
