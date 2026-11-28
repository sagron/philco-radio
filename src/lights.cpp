#include "lights.h"

#include "inputs.h"

#include <Adafruit_NeoPixel.h>

#include "app_state.h"
#include "config.h"
#include "selftest.h"

using philco::Band;

namespace lights {

// SK6812 RGBW, GRBW byte order, 800 kHz.
static Adafruit_NeoPixel strip(LED_COUNT, PIN_LED_DATA, NEO_GRBW + NEO_KHZ800);

struct RgbwColor {
  uint8_t R, G, B, W;
  constexpr RgbwColor(uint8_t r, uint8_t g, uint8_t b, uint8_t w) : R(r), G(g), B(b), W(w) {}
};
static uint32_t lastFrame = 0;

// Colors are (R, G, B, W) before global brightness.
static const RgbwColor WARM(0, 0, 0, 255);           // pure warm-white channel
static const RgbwColor FM_TINT(40, 18, 0, 200);      // warmer, amber-leaning glow for FM
static const RgbwColor DIM(0, 0, 0, 30);
static const RgbwColor BLUE(0, 40, 255, 0);
static const RgbwColor AMBER(255, 90, 0, 0);

static RgbwColor scale(const RgbwColor& c, float k) {
  k = constrain(k, 0.0f, 1.0f);
  return RgbwColor(uint8_t(c.R * k), uint8_t(c.G * k), uint8_t(c.B * k), uint8_t(c.W * k));
}

static float pulse(uint32_t now, uint32_t periodMs) {
  float ph = (now % periodMs) / float(periodMs);
  return 0.5f - 0.5f * cosf(ph * 2 * PI);  // 0..1..0
}

static void fill(uint16_t first, uint16_t count, const RgbwColor& c) {
  uint32_t packed = Adafruit_NeoPixel::Color(c.R, c.G, c.B, c.W);
  for (uint16_t i = first; i < first + count && i < LED_COUNT; i++) strip.setPixelColor(i, packed);
}

void begin() {
  strip.begin();
  strip.clear();
  strip.show();
}

// Phono drawer light, like the original's lamp switched by the compartment door: fades up
// when the drawer opens (radio on or off), down when it closes. Left open with the radio
// off, it goes out after 10 minutes.
static void drawDrawer(uint32_t now) {
  static float level = 0;
  static uint32_t last = 0, openedAt = 0;
  static bool wasOpen = false;
  bool open = inputs::drawerOpen();
  if (open && !wasOpen) openedAt = now;
  wasOpen = open;
  bool want = open && state.drawerLight && (state.power || now - openedAt < 10UL * 60 * 1000);
  float dt = (now - last) / 1000.0f;
  last = now;
  level += (want ? 1 : -1) * dt / (want ? 0.4f : 1.2f);  // up in 0.4 s, down in 1.2 s
  level = level < 0 ? 0 : level > 1 ? 1 : level;
  if (level > 0) fill(LED_DRAWER_FIRST, LED_DRAWER_COUNT, scale(WARM, level * state.drawerBright / 255.0f));
}

void render(uint32_t now) {
  if (now - lastFrame < 20) return;
  lastFrame = now;
  float bright = state.brightness / 255.0f;
  strip.clear();

  if (selftest::active()) {  // test patterns at full brightness
    using selftest::Leds;
    switch (selftest::leds()) {
      case Leds::Off: break;
      case Leds::White: fill(0, LED_COUNT, WARM); break;
      case Leds::Red: fill(0, LED_COUNT, RgbwColor(255, 0, 0, 0)); break;
      case Leds::Green: fill(0, LED_COUNT, RgbwColor(0, 255, 0, 0)); break;
      case Leds::Blue: fill(0, LED_COUNT, RgbwColor(0, 0, 255, 0)); break;
      case Leds::SwZone: fill(LED_SW_FIRST, LED_SW_COUNT, WARM); break;
      case Leds::AmZone: fill(LED_AM_FIRST, LED_AM_COUNT, WARM); break;
      case Leds::Chase: {  // one LED at a time, first to last: checks count and order
        uint16_t i = (now / 150) % LED_COUNT;
        fill(i, 1, RgbwColor(255, 60, 0, 120));
        break;
      }
    }
    strip.show();
    return;
  }

  if (!state.power) {
    drawDrawer(now);
    strip.show();
    return;
  }

  if (state.pairing) {
    fill(0, DIAL_LED_COUNT, scale(BLUE, bright * (0.15f + 0.85f * pulse(now, 1500))));
    drawDrawer(now);
    strip.show();
    return;
  }

  // Short flash when a sound profile is applied.
  float boost = 1.0f;
  if (now - state.profilePulseAt < 400) boost = 1.0f + 0.6f * (1.0f - (now - state.profilePulseAt) / 400.0f);

  if (state.source == Source::Radio) {
    float k = bright * (state.onStation ? 1.0f : 0.8f) * boost;
    if (state.netOk && state.noInternet) {
      // Internet down: a weak, wavering glow, like a station fading out.
      k = bright * (0.25f + 0.1f * pulse(now, 2300) + 0.05f * pulse(now, 700));
      RgbwColor c = scale(state.band == Band::FM ? FM_TINT : WARM, k);
      if (state.band == Band::AM) fill(LED_AM_FIRST, LED_AM_COUNT, c);
      else if (state.band == Band::SW) fill(LED_SW_FIRST, LED_SW_COUNT, c);
      else fill(0, DIAL_LED_COUNT, c);
    } else if (!state.netOk) {
      k = bright * (0.1f + 0.5f * pulse(now, 3000));
      RgbwColor c = scale(AMBER, k);
      if (state.band == Band::AM) fill(LED_AM_FIRST, LED_AM_COUNT, c);
      else if (state.band == Band::SW) fill(LED_SW_FIRST, LED_SW_COUNT, c);
      else fill(0, DIAL_LED_COUNT, c);
    } else if (state.band == Band::AM) {
      fill(LED_AM_FIRST, LED_AM_COUNT, scale(WARM, k));
    } else if (state.band == Band::SW) {
      fill(LED_SW_FIRST, LED_SW_COUNT, scale(WARM, k));
    } else {
      fill(0, DIAL_LED_COUNT, scale(FM_TINT, k));
    }
  } else {
    // Phono, Bluetooth, USB, network library, other internet radio: dimmed glow.
    fill(0, DIAL_LED_COUNT, scale(DIM, bright * boost * 2.0f));
  }
  drawDrawer(now);
  strip.show();
}

}  // namespace lights
