#pragma once
// Front panel: 4 rotary encoders (interrupt decoders) plus up to 8 pushbuttons, the 4 encoder
// pushes, the drawer switch and the pointer home switch on an MCP23017. What each control
// does is decided by panel.cpp from the app's control map.
#include <Arduino.h>

#include "controls.h"
#include "tap_hold.h"

constexpr int KNOB_COUNT = shantyman::KNOBS;
constexpr int KEY_COUNT = shantyman::MAX_KEYS;
constexpr int BTN_COUNT = KEY_COUNT + KNOB_COUNT;  // keys 0-7, then knob pushes 8-11
inline int keyBtn(int k) { return k; }
inline int pushBtn(int knob) { return KEY_COUNT + knob; }

struct InputEvents {
  int knob[KNOB_COUNT] = {0};  // detents turned since last poll (+ = clockwise)
  shantyman::ButtonEvent btn[BTN_COUNT] = {};
  bool drawerOpened = false;
  bool drawerClosed = false;
};

namespace inputs {

bool begin();                       // false if the MCP23017 isn't found
bool ok();                          // MCP23017 answered at startup
void poll(uint32_t now, InputEvents& ev);
bool isDown(int btn);
void setHoldMs(int btn, uint32_t ms);  // 0 = no hold event (taps fire on release)
bool homeSwitchClosed();            // read live from the MCP (used while homing)
bool drawerOpen();

}  // namespace inputs
