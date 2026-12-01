#pragma once
// Where each LED is. Zones normally share one SK6812 chain (data line 0); a light zone may instead
// sit on its own data pin (line 1..5), and zones on one pin chain together in list order.
// Where each LED of the main chain is. Along the strip come the dial's two scales and the
// drawer light (each 0 if not fitted), then up to 8 light zones the owner names and sizes in the
// app (a back-wall glow, a shelf strip, under-cabinet lights...), in that order. The firmware draws
// in "logical" order, each zone running the way its effects should move; a zone marked reversed is
// wired against that direction.
#include <cstdint>

namespace shantyman {

constexpr int LED_FIXED = 3;    // the two dial scales and the drawer
constexpr int LIGHT_ZONES = 8;  // the owner's own zones
constexpr int LED_ZONES = LED_FIXED + LIGHT_ZONES;
constexpr int LED_CHAINS = 6;   // data lines: the main chain (0) and up to 5 more pins
enum LedZone : uint8_t { ZoneSw, ZoneAm, ZoneDrawer, ZoneFirstLight };

struct LedLayout {
  uint16_t n[LED_ZONES] = {};  // LEDs per zone, in order along the strip
  uint16_t rev = 0;            // bit z: zone z reversed
  uint8_t chain[LED_ZONES] = {};  // data line of each zone (the dial and drawer are always on 0)

  uint16_t total() const;
  uint16_t start(int zone) const;  // first index of a zone
  // Logical index -> position on the strip (out-of-range indexes are returned unchanged).
  uint16_t phys(uint16_t i) const;
  uint16_t chainLength(int c) const;  // LEDs on one data line
  // Logical index -> its data line and position along that line (false if past every zone).
  bool place(uint16_t i, uint8_t& c, uint16_t& pos) const;
};

}  // namespace shantyman
