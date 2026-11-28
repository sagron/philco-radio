#include "lights.h"

#include <NeoPixelBus.h>

#include "app_state.h"
#include "config.h"

using philco::Band;

namespace lights {

static NeoPixelBus<NeoGrbwFeature, NeoSk6812Method> strip(LED_COUNT, PIN_LED_DATA);
static uint32_t lastFrame = 0;

// Colors are (R, G, B, W) before global brightness.
static const RgbwColor WARM(0, 0, 0, 255);           // pure warm-white channel
static const RgbwColor FM_TINT(40, 18, 0, 200);      // warmer, amber-leaning glow for FM
static const RgbwColor DIM(0, 0, 0, 30);
static const RgbwColor BLUE(0, 40, 255, 0);
static const RgbwColor AMBER(255, 90, 0, 0);

static RgbwColor scale(const RgbwColor& c, float k) {
  k = constrain(k, 0.0f, 1.0f);
  return RgbwColor(c.R * k, c.G * k, c.B * k, c.W * k);
}

static float pulse(uint32_t now, uint32_t periodMs) {
  float ph = (now % periodMs) / float(periodMs);
  return 0.5f - 0.5f * cosf(ph * 2 * PI);  // 0..1..0
}

static void fill(uint16_t first, uint16_t count, const RgbwColor& c) {
  for (uint16_t i = first; i < first + count && i < LED_COUNT; i++) strip.SetPixelColor(i, c);
}

void begin() {
  strip.Begin();
  strip.ClearTo(RgbwColor(0));
  strip.Show();
}

void render(uint32_t now) {
  if (now - lastFrame < 20) return;
  lastFrame = now;
  float bright = state.brightness / 255.0f;
  strip.ClearTo(RgbwColor(0));

  if (!state.power) {
    strip.Show();
    return;
  }

  if (state.pairing) {
    fill(0, LED_COUNT, scale(BLUE, bright * (0.15f + 0.85f * pulse(now, 1500))));
    strip.Show();
    return;
  }

  // Short flash when a sound profile is applied.
  float boost = 1.0f;
  if (now - state.profilePulseAt < 400) boost = 1.0f + 0.6f * (1.0f - (now - state.profilePulseAt) / 400.0f);

  if (state.source == Source::Radio) {
    float k = bright * (state.onStation ? 1.0f : 0.8f) * boost;
    if (!state.netOk) {
      k = bright * (0.1f + 0.5f * pulse(now, 3000));
      RgbwColor c = scale(AMBER, k);
      if (state.band == Band::AM) fill(LED_AM_FIRST, LED_AM_COUNT, c);
      else if (state.band == Band::SW) fill(LED_SW_FIRST, LED_SW_COUNT, c);
      else fill(0, LED_COUNT, c);
    } else if (state.band == Band::AM) {
      fill(LED_AM_FIRST, LED_AM_COUNT, scale(WARM, k));
    } else if (state.band == Band::SW) {
      fill(LED_SW_FIRST, LED_SW_COUNT, scale(WARM, k));
    } else {
      fill(0, LED_COUNT, scale(FM_TINT, k));
    }
  } else {
    // Phono, Bluetooth, USB, network library, other internet radio: dimmed glow.
    fill(0, LED_COUNT, scale(DIM, bright * boost * 2.0f));
  }
  strip.Show();
}

}  // namespace lights
