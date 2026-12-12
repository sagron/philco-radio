#pragma once
// Haptic knobs (Stage 1.5 option): one ESP32-C3 controller per knob on the I2C bus
// (lib/core/knob_proto.h). A knob without a controller falls back to its EC11 encoder.
//
// This side tells each knob how to feel (from its job in the control map: volume, tone,
// band, tuning), keeps its arrow pointing at the current value (the motor turns the knob
// when the value changes from the app), and reads its turns and push.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "inputs.h"

namespace knobs {

void begin();                     // after Wire is up: looks for the four controllers
bool present(int knob);
// Called by inputs::poll: detents turned since last time, and whether the push is down.
void poll(uint32_t now, int delta[KNOB_COUNT], bool pressed[KNOB_COUNT]);
int16_t position(int knob);       // the knob's current click (absolute; band knob = band)
void loop(uint32_t now);          // feel + arrow sync (main loop)
void zero(int knob);              // calibrate: the arrow is at its lowest mark now
void addStatus(JsonArray a);      // for the app: which knobs are haptic, position, sensor
// A power cut: the knob controllers are dark, so leave them alone; when it's over, look for them
// again and send each its feel (src/outage.cpp).
void suspend(bool on);

}  // namespace knobs
