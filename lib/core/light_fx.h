#pragma once
// Dial light effects. Each turns the mode's color into a per-LED brightness (and, for color
// drift, a hue shift) for one scale of the dial, counted left to right.
#include <cstdint>

#include "music_vis.h"

namespace philco {

enum class LightFx : uint8_t {
  Steady, Breathe, Flicker, Drift,                          // need nothing extra
  MusicLevel, MusicBeat, MusicVu, MusicSpectrum,            // need the line-in ADC
  Count
};
const char* lightFxName(LightFx f);
bool lightFxFromName(const char* n, LightFx& out);
inline bool lightFxIsMusic(LightFx f) { return f >= LightFx::MusicLevel && f < LightFx::Count; }

struct FxPixel {
  float k = 1;         // brightness multiplier 0..1
  float hueShift = 0;  // degrees
};

// Kept between frames (one per dial).
struct FxState {
  uint32_t lastBeats = 0;
  float beatEnv = 0;
  uint32_t lastMs = 0;
};

// amount: 0..1, how strong the effect is. `music` may be quiet or absent: music effects then
// fall back to a gentle breathe, so the dial never just sits there or goes dark.
void renderFx(LightFx fx, float amount, uint32_t nowMs, const MusicFeatures& music, FxState& st,
              uint16_t n, FxPixel* out);

// Shift the hue of an RGB color by `deg` (white channel untouched by the caller).
void hueRotate(uint8_t& r, uint8_t& g, uint8_t& b, float deg);

}  // namespace philco
