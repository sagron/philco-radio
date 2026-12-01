#pragma once
// Infrared remote: an IR receiver module (TSOP38238, VS1838B and the like: 3.3 V, GND, OUT) on the
// pin set in Setup → Controls. Its buttons are learned in the app and each does any panel action
// (lib/core/ir_decode.h decodes the frames; panel.cpp runs the actions).
#include <Arduino.h>

namespace ir {

void begin(int pin);         // at start-up, from the control map (-1: none fitted)
void poll(uint32_t now, bool act = true);  // main loop: decode finished frames, act on them (not in the hardware test)
String lastCode();           // the last code seen, for the hardware test ("" none yet)
int pin();
// Learning: the next button pressed is reported to the app ({type: "irCode", code}) instead of
// doing anything; ends after one button or 30 s.
void learn(bool on);
bool fitted();

}  // namespace ir
