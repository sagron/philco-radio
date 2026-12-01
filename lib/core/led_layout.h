#pragma once
// Where each LED of the one SK6812 chain is. Along the strip come the dial's two scales and the
// drawer light (each 0 if not fitted), then up to 8 light zones the owner names and sizes in the
// app (a back-wall glow, a shelf strip, under-cabinet lights...), in that order. The firmware draws
// in "logical" order, each zone running the way its effects should move; a zone marked reversed is
// wired against that direction.
#include <cstdint>

namespace shantyman {

constexpr int LED_FIXED = 3;    // the two dial scales and the drawer
constexpr int LIGHT_ZONES = 8;  // the owner's own zones
constexpr int LED_ZONES = LED_FIXED + LIGHT_ZONES;
enum LedZone : uint8_t { ZoneSw, ZoneAm, ZoneDrawer, ZoneFirstLight };

struct LedLayout {
  uint16_t n[LED_ZONES] = {};  // LEDs per zone, in order along the strip
  uint16_t rev = 0;            // bit z: zone z reversed

  uint16_t total() const;
  uint16_t start(int zone) const;  // first index of a zone
  // Logical index -> position on the strip (out-of-range indexes are returned unchanged).
  uint16_t phys(uint16_t i) const;
};

}  // namespace shantyman
