#pragma once
// Front panel: up to 4 knob slots (haptic knobs, rotary encoders or sliders/potentiometers) and
// up to 8 buttons, each wired to the MCP23017 or straight to a controller pin, plus the drawer
// switch and the pointer home switch on the MCP23017. Where each is wired, and what it does, come
// from the app's control map (panel.cpp).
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
  int pot[KNOB_COUNT] = {-1, -1, -1, -1};  // a slider/pot's new level 0..1000, or -1 (no change)
  shantyman::ButtonEvent btn[BTN_COUNT] = {};
  bool drawerOpened = false;
  bool drawerClosed = false;
};

namespace inputs {

bool begin();                       // false if the MCP23017 isn't found
void configure(const shantyman::ControlMap& m);  // where each control is wired (at start-up)
bool isPot(int knob);
bool ok();                          // MCP23017 answered at startup
void poll(uint32_t now, InputEvents& ev);
bool isDown(int btn);
void setHoldMs(int btn, uint32_t ms);  // 0 = no hold event (taps fire on release)
bool homeSwitchClosed();            // read live from the MCP (used while homing)
bool drawerOpen();
// A pin the app may not give to a light: the board's own pins, or one a control is wired to.
bool pinBusy(int p);
bool pinReserved(int p);  // just the board's own pins (I2C, LED data, audio, relays…)
// The I/O expander beyond the controls (src/outage.cpp). Pins 7 and 15 (GPA7, GPB7) are outputs:
// the MCP23017 can't read them reliably.
void reserveExpander(int p);           // a pin no button may be read from (the mains sense)
bool expanderBits(uint16_t& bits);     // the 16 pins as poll() last read them; false: no expander
bool readExpanderNow(uint16_t& bits);  // read them now (at start-up, before the first poll)
void expanderWrite(int p, bool high);  // drive a pin (made an output)

}  // namespace inputs
