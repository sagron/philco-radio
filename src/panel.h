#pragma once
// Front-panel behaviour: turns button and knob events into actions using the control map
// the app edits (Setup → Controls), saved in /controls.json.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "controls.h"
#include "inputs.h"

namespace panel {

void begin();                          // load the map (or the original layout)
void handle(const InputEvents& ev);    // main loop, when not in the hardware test
void touch(int i, bool hold);          // a touchscreen button on the display
void run(const shantyman::Binding& b);    // perform one action
void run(const shantyman::Binding& b, int key);  // from key `key` (for hold-to-store)
uint32_t revision();                   // bumps when the map changes (save, reset, store)
const shantyman::ControlMap& map();
void toJson(JsonObject o);
bool fromJson(JsonVariantConst v);     // validate, apply and save; false if malformed
void reset();                          // back to the default layout

}  // namespace panel
