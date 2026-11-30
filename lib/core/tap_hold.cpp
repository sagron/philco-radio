#include "tap_hold.h"

namespace shantyman {

ButtonEvent TapHold::update(bool rawPressed, uint32_t now) {
  if (rawPressed != raw_) {
    raw_ = rawPressed;
    rawChangedAt_ = now;
  }
  if (raw_ != stable_ && (uint32_t)(now - rawChangedAt_) >= debounceMs_) {
    stable_ = raw_;
    if (stable_) {
      pressedAt_ = now;
      holdFired_ = hold2Fired_ = false;
    } else if (!holdFired_) {
      return ButtonEvent::Tap;
    }
  }
  if (stable_) {
    uint32_t held = now - pressedAt_;
    if (!holdFired_ && holdMs_ && held >= holdMs_) {
      holdFired_ = true;
      return ButtonEvent::Hold;
    }
    if (holdFired_ && !hold2Fired_ && hold2Ms_ && held >= hold2Ms_) {
      hold2Fired_ = true;
      return ButtonEvent::Hold2;
    }
  }
  return ButtonEvent::None;
}

}  // namespace shantyman
