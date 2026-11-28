#pragma once
// Dial lights (SK6812 RGBW behind the dial glass), drawn from the current state.
#include <Arduino.h>

namespace lights {

void begin();
void render(uint32_t now);  // call every loop; redraws at ~50 fps

}  // namespace lights
