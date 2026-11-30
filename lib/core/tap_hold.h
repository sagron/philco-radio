#pragma once
// Debounced button with tap and hold detection. Feed it the raw pressed state and the
// current time; it returns at most one event per call.
//
// A hold fires once while the button is still down, as soon as it has been held for
// holdMs. Releasing after a hold produces no tap. A second, longer hold (hold2Ms) can be
// set for things like "hold 10 s = restart".
#include <stdint.h>

namespace shantyman {

enum class ButtonEvent : uint8_t { None, Tap, Hold, Hold2 };

class TapHold {
 public:
  TapHold(uint32_t holdMs = 1500, uint32_t hold2Ms = 0, uint32_t debounceMs = 25)
      : holdMs_(holdMs), hold2Ms_(hold2Ms), debounceMs_(debounceMs) {}

  ButtonEvent update(bool rawPressed, uint32_t nowMs);
  bool isDown() const { return stable_; }
  void setHoldMs(uint32_t ms) { holdMs_ = ms; }

 private:
  uint32_t holdMs_, hold2Ms_, debounceMs_;
  bool raw_ = false, stable_ = false;
  uint32_t rawChangedAt_ = 0, pressedAt_ = 0;
  bool holdFired_ = false, hold2Fired_ = false;
};

}  // namespace shantyman
