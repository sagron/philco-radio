#pragma once
// Keeps the LED strip inside its share of the 5 V supply. SK6812 RGBW draws about 20 mA per
// channel at full level (so up to ~80 mA per LED with all four on) plus ~1 mA idle.
#include <cstddef>
#include <cstdint>

namespace shantyman {

// Estimated strip current for raw channel bytes (any order, `channels` per LED).
uint32_t ledCurrentMa(const uint8_t* bytes, size_t leds, int channels = 4);

// Factor (0..1] to scale every channel by so the strip stays within budgetMa.
float ledPowerScale(const uint8_t* bytes, size_t leds, uint32_t budgetMa, int channels = 4);

}  // namespace shantyman
