#pragma once
// What each haptic knob feels like, and where its arrow should point, from what the knob
// does (control map) and the radio's state. Shared by the main ESP32's knob driver.
#include <stdint.h>

#include "bands.h"
#include "controls.h"
#include "haptic.h"

namespace shantyman {

// Feel: 0 = no clicks (free), 1 = light, 2 = medium (default), 3 = firm.
HapticConfig hapticFor(KnobTurn turn, bool offAtMin, uint8_t feel, Band band);

struct KnobValues {
  bool power = true;
  int volume = 0;    // 0..100
  int treble = 0;    // -10..10
  int bass = 0;      // -10..10
  Band band = Band::FM;
  bool onRadio = true;  // radio source (the band knob shows the band only then)
  uint32_t khz = 0;
};

// The position the knob's arrow should be at. Returns false if this knob has nothing to
// show (tuning on another source, or a knob with no turn action).
bool positionFor(KnobTurn turn, bool offAtMin, const KnobValues& v, int16_t& pos);

}  // namespace shantyman
