#pragma once
// Power-outage mode (Stage 2.5; the design is claude/outage-mode.md in the project). A cabinet
// battery (a LiFePO4 mini UPS) runs the radio's core: this controller, both receivers, the I/O
// expander and the LED strip (moved onto the battery by a relay). When the mains goes, the WiiM,
// the sub, the knobs and the dial motor go dark; the radio keeps watching for weather alerts, plays
// them and the live broadcast on the board's own speaker, and lights the room softly.
//
// The mains comes in on the I/O expander (MCP_MAINS_SENSE: the main 5 V through a divider) and the
// battery meter is an INA219 on the UPS's output (INA219_BATTERY_ADDR). Nothing happens until the
// cabinet battery is ticked as fitted in Setup → Power cut.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "outage_logic.h"

namespace outage {

void begin();             // after inputs::begin(): settings, the meter, and the mains as it reads now
void loop(uint32_t now);  // after inputs::poll()
bool fitted();            // the cabinet battery is set up
bool active();            // on battery now
shantyman::OutageScene scene();  // the emergency light's levels now (src/lights.cpp)
bool lowBattery();        // a quarter or less left (the dial's slow amber breath)
bool locator();           // the faint blink while the light is off (a setting)
// A front-panel key in a power cut: silences an alert that's sounding, else turns the light on or off.
void keyTap();
void setLight(int on);    // from the app: 1 on, 0 off, -1 the other way
void addState(JsonObject d);   // d["mains"]: everyone (it's on every screen in a power cut)
void addConfig(JsonObject o);  // the settings (admins; not in guests' state)
bool setConfig(JsonVariantConst in, String& err);

}  // namespace outage
