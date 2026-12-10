#pragma once
// Infrared remote frames: turns the timings an IR receiver (TSOP38238 and the like) sees into a
// short code that names one button. Pure C++, unit-tested on a PC.
//
// Timings are microseconds, alternating mark (carrier on: the receiver's output low) and space,
// starting with a mark. Known formats decode to their own data, so a button keeps its code
// however it's pressed:
//   N........ NEC and its extended form (32 bits as sent)    "N20DF10EF"
//   S........ Samsung (32 bits)                               "SE0E040BF"
//   Y.....    Sony SIRC, 12/15/20 bits (bit count, data)      "Y0C0095"
//   R...      Philips RC5, toggle bit left out                "R1050"
//   H........ anything else: a hash of the timing pattern     "H5A0C33E1"
// Every code is 1 letter + upper-case hex, at most 15 characters.
#include <stddef.h>
#include <stdint.h>

#include <string>

namespace shantyman {

struct IrResult {
  std::string code;     // "" if the frame was noise
  bool repeat = false;  // an NEC "still held" frame (no code of its own; the last button repeats)
};

IrResult irDecode(const uint16_t* us, size_t n);

// Is this a code irDecode could have made (for codes coming back from the app)?
bool irCodeValid(const std::string& code);

// Press, hold and repeat: remotes keep sending while a button is held (NEC sends repeat frames,
// most others send the whole frame again every 45-110 ms). feed() is given each decoded frame and
// says whether to act: once at the press, then, for actions that step (volume, tuning), again
// every repeatMs after an initial delay, like holding a key on a keyboard.
struct IrPresses {
  std::string last;
  uint32_t lastSeen = 0, pressedAt = 0, firedAt = 0;
  // Press: act now. Repeat: a stepping button still held. Tap / Hold: for a button with a hold
  // action, let go before holdMs, or held to holdMs (once per press).
  enum Kind { Nothing, Press, Repeat, Tap, Hold };
  // holdMs 0: the button has no hold action (Press at once, Repeat while held if it steps). Else
  // nothing happens on the press itself: Hold once it has lasted holdMs, or Tap from tick() when
  // it's let go before that. A remote says nothing when a button is let go, so "let go" is no frame
  // for gapMs (remotes repeat every 100-110 ms while a button is down).
  Kind feed(const IrResult& r, uint32_t nowMs, bool steps, uint32_t delayMs = 450, uint32_t repeatMs = 150,
            uint32_t gapMs = 200, uint32_t holdMs = 0);
  // Call often, frames or not: Tap once a hold-able button has been let go before its hold.
  Kind tick(uint32_t nowMs, uint32_t gapMs = 200);
  bool pendingTap = false;  // a hold-able button is down and its hold hasn't fired
  uint32_t holdMs = 0;      // the current press's
};

}  // namespace shantyman
