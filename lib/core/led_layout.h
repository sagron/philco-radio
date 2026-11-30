#pragma once
// Where each LED of the one SK6812 chain is. The firmware draws in "logical" order, zone by
// zone, each zone running the way its effects should move:
//   0 shortwave scale   left to right
//   1 broadcast scale   left to right
//   2 phono drawer      left to right
//   3 back wall, left side    bottom to top
//   4 back wall, top          left to right
//   5 back wall, right side   top to bottom
//   6 floor glow        left to right (under the base, lighting the floor)
// so on the back wall an effect climbs the left side, crosses the top and comes down the right.
// On the strip the zones follow one another in that order, except that the back wall may be
// wired from the right side (right side, top, left side); the floor glow is always last. A zone marked reversed is wired
// against its logical direction.
#include <cstdint>

namespace shantyman {

constexpr int LED_ZONES = 7;
enum LedZone : uint8_t { ZoneSw, ZoneAm, ZoneDrawer, ZoneBackLeft, ZoneBackTop, ZoneBackRight, ZoneFloor };

// Bits of LedLayout::rev (and of the saved setting): one per zone, plus where the back wall's
// wiring starts.
constexpr uint8_t LED_REV_ZONE_MASK = 0x7F;
constexpr uint8_t LED_BACK_FROM_RIGHT = 0x80;

struct LedLayout {
  uint16_t n[LED_ZONES] = {};  // LEDs per zone, logical order
  uint8_t rev = 0;             // bit z: zone z reversed; LED_BACK_FROM_RIGHT: back wired from the right

  uint16_t total() const;
  uint16_t start(int zone) const;      // first logical index of a zone
  uint16_t backCount() const { return n[ZoneBackLeft] + n[ZoneBackTop] + n[ZoneBackRight]; }
  // Logical index -> position on the strip (out-of-range indexes are returned unchanged).
  uint16_t phys(uint16_t i) const;
};

}  // namespace shantyman
