#pragma once
// The LED strip: dial lights (SK6812 RGBW behind the dial glass), the phono drawer light and
// the back-wall and floor glows, drawn from the current state.
#include <Arduino.h>

namespace lights {

void begin();
// LEDs per zone (app setting); reversed is shantyman::LedLayout::rev.
void setLayout(uint16_t sw, uint16_t am, uint16_t drawer, uint16_t backL, uint16_t backTop, uint16_t backR,
               uint16_t floor, uint8_t reversed);
void render(uint32_t now);  // call every loop; redraws at ~50 fps
// Which mode's colors are showing: 0 FM, 1 AM, 2 SW, 3 Phono, 4 Bluetooth, 5 other, 6 radio off.
int colorMode();

}  // namespace lights
