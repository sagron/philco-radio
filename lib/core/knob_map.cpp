#include "knob_map.h"

#include <math.h>

namespace shantyman {

static constexpr float DEG = (float)M_PI / 180.0f;
static constexpr float SWEEP = 300.0f;  // the original pots turned about 300 degrees

HapticConfig hapticFor(KnobTurn turn, bool offAtMin, uint8_t feel, Band band) {
  static const float SCALE[] = {0.0f, 0.5f, 1.0f, 1.6f};
  float s = SCALE[feel > 3 ? 3 : feel];
  HapticConfig c;
  switch (turn) {
    case KnobTurn::Volume:  // 0..100 in steps of 2
      c.minPos = 0;
      c.maxPos = 50;
      c.width = SWEEP / 50 * DEG;
      c.detent = 0.25f;
      break;
    case KnobTurn::Treble:
    case KnobTurn::Bass:  // -10..10
      c.minPos = -10;
      c.maxPos = 10;
      c.width = SWEEP / 20 * DEG;
      c.detent = 0.4f;
      break;
    case KnobTurn::Band:  // AM, SW, FM: three firm detents
      c.minPos = 0;
      c.maxPos = 2;
      c.width = 40 * DEG;
      c.detent = 0.9f;
      break;
    case KnobTurn::Tune: {  // one click per tuning step, stops at the band ends
      const BandInfo& b = bandInfo(band);
      c.minPos = 0;
      c.maxPos = (int16_t)((b.maxKhz - b.minKhz) / b.stepKhz);
      c.width = 7.5f * DEG;
      c.detent = 0.2f;
      break;
    }
    default:  // no turn action: free, light clicks, no stops
      c.bounded = false;
      c.width = 15 * DEG;
      c.detent = 0.15f;
      break;
  }
  if (offAtMin && (turn == KnobTurn::Volume || turn == KnobTurn::Treble || turn == KnobTurn::Bass)) {
    c.minPos -= 1;  // one more notch below the minimum: off
    c.offClick = true;
  }
  c.detent *= s;
  c.endStop = feel == 0 ? 0.0f : 1.0f;
  return c;
}

bool positionFor(KnobTurn turn, bool offAtMin, const KnobValues& v, int16_t& pos) {
  bool offNotch = offAtMin && !v.power;
  switch (turn) {
    case KnobTurn::Volume: pos = offNotch ? -1 : (int16_t)(v.volume / 2); return true;
    case KnobTurn::Treble: pos = offNotch ? -11 : (int16_t)v.treble; return true;
    case KnobTurn::Bass: pos = offNotch ? -11 : (int16_t)v.bass; return true;
    case KnobTurn::Band:
      if (!v.onRadio) return false;
      pos = (int16_t)v.band;
      return true;
    case KnobTurn::Tune: {
      if (!v.onRadio || !v.khz) return false;
      const BandInfo& b = bandInfo(v.band);
      long p = ((long)v.khz - (long)b.minKhz) / (long)b.stepKhz;
      pos = (int16_t)(p < 0 ? 0 : p);
      return true;
    }
    default: return false;
  }
}

}  // namespace shantyman
