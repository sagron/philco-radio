#pragma once
// Color conversions for voice control and lighting scenes (host-tested). The strip is RGBW,
// colors are 0xRRGGBBWW.
#include <cstdint>
#include <string>

namespace shantyman {

// "#rrggbb" (or "rrggbb") → RGBW: the white part of the color goes to the white LED.
bool rgbHexToRgbw(const std::string& hex, uint32_t& out);
// RGBW → "#rrggbb" as it looks (white added back into each channel).
std::string rgbwToHex(uint32_t rgbw);
// A white of this color temperature (1800–9000 K): warm adds red, cool adds blue.
uint32_t kelvinToRgbw(int kelvin);

}  // namespace shantyman
