#pragma once
// The LED strip: dial lights (SK6812 RGBW behind the dial glass), the drawer light and the owner's
// light zones (strips on the chain, dimmable lamps on pins), drawn from the current state.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace lights {

void begin();
// Lay the strip out again from the saved zone sizes (after the app changes them).
void applyLayout();
void render(uint32_t now);  // call every loop; redraws at ~50 fps
// Which mode's colors are showing: 0 FM, 1 AM, 2 SW, 3 Phono, 4 Bluetooth, 5 other, 6 radio off.
int colorMode();
// The data lines as laid out now, for the hardware test: [{pin, leds, rgb}].
void linesJson(JsonArray a);
// What the strip drew in the last frame, in mA (an estimate from its channel levels; src/outage.cpp
// uses it when there's no battery meter).
uint32_t stripMa();
// What the emergency light can use (src/outage.cpp, for the app): dial LEDs, and strip zones on the
// main data line (the back-wall and floor glow).
void emergencyLights(bool& dial, bool& glow);

}  // namespace lights
