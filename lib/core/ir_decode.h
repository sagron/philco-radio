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
  enum Kind { Nothing, Press, Repeat };
  Kind feed(const IrResult& r, uint32_t nowMs, bool steps, uint32_t delayMs = 450, uint32_t repeatMs = 150,
            uint32_t gapMs = 200);
};

}  // namespace shantyman
