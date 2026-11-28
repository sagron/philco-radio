#pragma once
// Dial lights (SK6812 RGBW behind the dial glass), drawn from the current state.
#include <Arduino.h>

namespace lights {

void begin();
void setLayout(uint16_t sw, uint16_t am, uint16_t drawer, uint8_t reversed);  // LEDs per zone (app setting)
void render(uint32_t now);  // call every loop; redraws at ~50 fps

}  // namespace lights
