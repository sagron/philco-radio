#pragma once
// Front panel: 4 rotary encoders (ESP32 pulse counters) plus pushbuttons, encoder pushes,
// drawer switch and pointer home switch on an MCP23017.
#include <Arduino.h>

#include "tap_hold.h"

enum class Knob : uint8_t { Volume, Treble, Bass, Tune };
enum class Btn : uint8_t { Power, AM, SW, FM, Phono, VolPush, TrebPush, BassPush, TunePush };
constexpr int KNOB_COUNT = 4;
constexpr int BTN_COUNT = 9;

struct InputEvents {
  int knob[KNOB_COUNT] = {0};  // detents turned since last poll (+ = clockwise)
  philco::ButtonEvent btn[BTN_COUNT] = {};
  bool drawerOpened = false;
  bool drawerClosed = false;
};

namespace inputs {

bool begin();                       // false if the MCP23017 isn't found
bool ok();                          // MCP23017 answered at startup
void poll(uint32_t now, InputEvents& ev);
bool isDown(Btn b);
bool homeSwitchClosed();            // read live from the MCP (used while homing)
bool drawerOpen();

}  // namespace inputs
