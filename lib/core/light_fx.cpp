#include "light_fx.h"

#include <cmath>
#include <cstring>

namespace philco {

static const char* const NAMES[] = {"steady", "breathe", "flicker", "drift",
                                    "musicLevel", "musicBeat", "musicVu", "musicSpectrum"};

const char* lightFxName(LightFx f) {
  return f < LightFx::Count ? NAMES[(int)f] : "steady";
}

bool lightFxFromName(const char* n, LightFx& out) {
  for (int i = 0; i < (int)LightFx::Count; i++)
    if (n && !strcmp(n, NAMES[i])) {
      out = (LightFx)i;
      return true;
    }
  return false;
}

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// Smooth 1-D value noise: like a bulb filament wavering, never jumpy.
static float hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352d;
  x ^= x >> 15;
  x *= 0x846ca68b;
  x ^= x >> 16;
  return (x & 0xffff) / 65535.0f;
}
static float noise(float t, uint32_t seed) {
  uint32_t i = (uint32_t)t;
  float f = t - i, u = f * f * (3 - 2 * f);
  return hash(i * 2654435761u + seed) * (1 - u) + hash((i + 1) * 2654435761u + seed) * u;
}

static float breathe(uint32_t now, float period) {
  float ph = std::fmod(now / 1000.0f, period) / period;
  return 0.5f - 0.5f * std::cos(ph * 2 * float(M_PI));  // 0..1..0
}

void renderFx(LightFx fx, float amount, uint32_t now, const MusicFeatures& m, FxState& st,
              uint16_t n, FxPixel* out) {
  amount = clamp01(amount);
  float dt = st.lastMs ? (now - st.lastMs) / 1000.0f : 0;
  st.lastMs = now;
  for (uint16_t i = 0; i < n; i++) out[i] = FxPixel();
  if (!n) return;

  if (lightFxIsMusic(fx) && !m.active) {  // no sound to follow: breathe gently instead
    float k = 1 - 0.5f * amount * breathe(now, 5.0f);
    for (uint16_t i = 0; i < n; i++) out[i].k = k;
    return;
  }

  switch (fx) {
    case LightFx::Steady:
    case LightFx::Count:
      break;
    case LightFx::Breathe: {
      float k = 1 - amount * breathe(now, 4.0f);
      for (uint16_t i = 0; i < n; i++) out[i].k = k;
      break;
    }
    case LightFx::Flicker:  // each LED wavers a little on its own, like old bulbs
      for (uint16_t i = 0; i < n; i++) {
        float v = 0.6f * noise(now / 90.0f, i * 7919u) + 0.4f * noise(now / 23.0f, i * 104729u + 1);
        out[i].k = 1 - amount * 0.6f * v;
      }
      break;
    case LightFx::Drift: {  // the color wanders slowly around the chosen one
      float h = amount * 180 * std::sin(now / 1000.0f * 2 * float(M_PI) / 60.0f);
      for (uint16_t i = 0; i < n; i++) out[i].hueShift = h;
      break;
    }
    case LightFx::MusicLevel: {
      float k = (1 - amount) + amount * m.level;
      for (uint16_t i = 0; i < n; i++) out[i].k = k;
      break;
    }
    case LightFx::MusicBeat: {
      st.beatEnv *= std::exp(-dt / 0.18f);
      if (m.beats != st.lastBeats) st.beatEnv = 1;
      st.lastBeats = m.beats;
      float k = (1 - amount) * 0.35f + amount * st.beatEnv + (1 - amount) * 0.65f * m.bass;
      for (uint16_t i = 0; i < n; i++) out[i].k = clamp01(k);
      break;
    }
    case LightFx::MusicVu: {  // fills left to right with loudness; the edge LED fades
      float lit = m.level * n, floor = 1 - amount;
      for (uint16_t i = 0; i < n; i++) out[i].k = floor + (1 - floor) * clamp01(lit - i);
      break;
    }
    case LightFx::MusicSpectrum: {  // low notes on the left, high on the right
      float floor = 1 - amount;
      for (uint16_t i = 0; i < n; i++) {
        int b = (int)((i + 0.5f) * MUSIC_BANDS / n);
        out[i].k = floor + (1 - floor) * m.bands[b < MUSIC_BANDS ? b : MUSIC_BANDS - 1];
      }
      break;
    }
  }
}

void hueRotate(uint8_t& r, uint8_t& g, uint8_t& b, float deg) {
  if (deg == 0) return;
  float R = r / 255.0f, G = g / 255.0f, B = b / 255.0f;
  float mx = std::fmax(R, std::fmax(G, B)), mn = std::fmin(R, std::fmin(G, B)), d = mx - mn;
  if (d <= 0) return;  // grey or pure warm white: no hue to turn
  float h = mx == R ? std::fmod((G - B) / d, 6.0f) : mx == G ? (B - R) / d + 2 : (R - G) / d + 4;
  h = std::fmod(h * 60 + deg + 720, 360.0f) / 60;
  float s = d, x = s * (1 - std::fabs(std::fmod(h, 2.0f) - 1)), o = mx - s;
  float rr = 0, gg = 0, bb = 0;
  switch ((int)h) {
    case 0: rr = s, gg = x; break;
    case 1: rr = x, gg = s; break;
    case 2: gg = s, bb = x; break;
    case 3: gg = x, bb = s; break;
    case 4: rr = x, bb = s; break;
    default: rr = s, bb = x; break;
  }
  r = uint8_t((rr + o) * 255 + 0.5f);
  g = uint8_t((gg + o) * 255 + 0.5f);
  b = uint8_t((bb + o) * 255 + 0.5f);
}

}  // namespace philco
