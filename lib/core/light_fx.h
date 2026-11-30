#pragma once
// Dial light effects. Each turns the mode's color into a per-LED brightness (and, for color
// drift, a hue shift) for one scale of the dial, counted left to right.
#include <cstdint>

#include "music_vis.h"

namespace shantyman {

enum class LightFx : uint8_t {
  Steady, Breathe, Flicker, Drift, Rainbow, ColorCycle, Wave, Scanner, Chase, Twinkle,  // need nothing extra
  MusicLevel, MusicBeat, MusicVu, MusicSpectrum, MusicRainbow,                         // need the line-in ADC
  Count
};
const char* lightFxName(LightFx f);
bool lightFxFromName(const char* n, LightFx& out);
inline bool lightFxIsMusic(LightFx f) { return f >= LightFx::MusicLevel && f < LightFx::Count; }

struct FxPixel {
  float k = 1;         // brightness multiplier 0..1
  float hueShift = 0;  // degrees, turns the mode's own color
  float hue = -1;      // 0..360: a full-color hue in place of the mode's color (rainbows); -1 = none
};

// Kept between frames (one per dial).
struct FxState {
  uint32_t lastBeats = 0;
  float beatEnv = 0;
  uint32_t lastMs = 0;
  float t = 0;         // effect time in seconds, run faster or slower by the speed setting
  float beatHue = 0;   // music rainbow: where the colors have stepped to
};

// amount: 0..1, how strong the effect is. speed: 0..1, 0.5 is normal, each end 4x slower/faster. `music` may be quiet or absent: music effects then
// fall back to a gentle breathe, so the dial never just sits there or goes dark.
void renderFx(LightFx fx, float amount, float speed, uint32_t nowMs, const MusicFeatures& music, FxState& st,
              uint16_t n, FxPixel* out);

// A fully saturated color for a hue in degrees.
void hueColor(float deg, uint8_t& r, uint8_t& g, uint8_t& b);

// Shift the hue of an RGB color by `deg` (white channel untouched by the caller).
void hueRotate(uint8_t& r, uint8_t& g, uint8_t& b, float deg);

}  // namespace shantyman
