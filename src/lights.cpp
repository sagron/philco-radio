#include "lights.h"

#include "inputs.h"

#include <Adafruit_NeoPixel.h>

#include "app_state.h"
#include "config.h"
#include "light_fx.h"
#include "led_power.h"
#include "music_in.h"
#include "selftest.h"

using philco::Band;

namespace lights {

// SK6812 RGBW, GRBW byte order, 800 kHz.
static Adafruit_NeoPixel strip(LED_COUNT, PIN_LED_DATA, NEO_GRBW + NEO_KHZ800);
// Zone sizes, set from the app (Setup -> Settings -> LED layout); config.h gives the defaults.
// Order along the strip: shortwave scale, broadcast (AM) scale, the phono drawer, then the
// back-wall glow.
static uint16_t swN = LED_SW_COUNT, amN = LED_AM_COUNT, drN = LED_DRAWER_COUNT, bkN = LED_BACK_COUNT;
static uint8_t revMask = 0;  // bit 0 shortwave, 1 broadcast, 2 drawer, 3 back: zone wired right to left
static uint16_t totalN() { return swN + amN + drN + bkN; }

// Logical LED index (0 = left end of the shortwave scale, counting left to right through
// each zone in strip order) to its physical place on the strip. A reversed zone is one whose
// strip runs right to left, e.g. a serpentine run from the end of one scale to the next.
static uint16_t phys(uint16_t i) {
  uint16_t start = 0;
  const uint16_t n[4] = {swN, amN, drN, bkN};
  for (int z = 0; z < 4; z++) {
    if (i < start + n[z]) return (revMask >> z & 1) ? start + n[z] - 1 - (i - start) : i;
    start += n[z];
  }
  return i;
}

struct RgbwColor {
  uint8_t R, G, B, W;
  constexpr RgbwColor(uint8_t r, uint8_t g, uint8_t b, uint8_t w) : R(r), G(g), B(b), W(w) {}
};
static uint32_t lastFrame = 0;

// Colors are (R, G, B, W) before global brightness.
static const RgbwColor WARM(0, 0, 0, 255);           // pure warm-white channel
static const RgbwColor FM_TINT(40, 18, 0, 200);      // warmer, amber-leaning glow for FM

static RgbwColor unpack(uint32_t v) { return RgbwColor(v >> 24, v >> 16, v >> 8, v); }

// Which per-mode color set applies now (see AppState::ledColor).
int colorMode() {  // which mode's colors are showing (also used by voice control)
  if (!state.power) return 6;
  switch (state.source) {
    case Source::Radio: return state.band == Band::FM ? 0 : state.band == Band::AM ? 1 : 2;
    case Source::Phono: return 3;
    case Source::Bluetooth: return 4;
    default: return 5;
  }
}

static RgbwColor scale(const RgbwColor& c, float k);
static void fill(uint16_t first, uint16_t count, const RgbwColor& c);

// One scale of the dial in the mode's color and effect; k is the overall brightness.
static philco::FxPixel fxPx[LED_MAX];
static void drawScale(uint16_t first, uint16_t count, int mode, float k, philco::FxState& st, uint32_t now,
                      const philco::MusicFeatures& m) {
  if (count > LED_MAX) count = LED_MAX;
  float amount = state.ledFxAmt[mode] / 100.0f;
  philco::renderFx((philco::LightFx)state.ledFx[mode], amount, state.ledFxSpeed[mode] / 100.0f, now, m, st,
                   count, fxPx);
  for (uint16_t i = 0; i < count; i++) {
    RgbwColor c = unpack(state.ledColor[mode][0]);
    philco::hueRotate(c.R, c.G, c.B, fxPx[i].hueShift);
    if (fxPx[i].hue >= 0) {  // rainbows: strength blends from the mode's color to full color
      uint8_t r, g, b;
      philco::hueColor(fxPx[i].hue, r, g, b);
      c = RgbwColor(c.R + (r - c.R) * amount, c.G + (g - c.G) * amount, c.B + (b - c.B) * amount, c.W * (1 - amount));
    }
    fill(first + i, 1, scale(c, k * fxPx[i].k));
  }
}

// The dial for the current mode: AM and shortwave light their own scale, the rest both.
// Each scale runs the effect on its own, so a VU meter or spectrum spans each scale.
static philco::FxState fxSw, fxAm;
static void drawDial(float k, uint32_t now) {
  philco::MusicFeatures m = music::features();
  int mode = colorMode();
  bool radio = state.power && state.source == Source::Radio;
  if (!radio || state.band != Band::AM) drawScale(0, swN, mode, k, fxSw, now, m);
  if (!radio || state.band != Band::SW) drawScale(swN, amN, mode, k, fxAm, now, m);
}

static RgbwColor scale(const RgbwColor& c, float k) {
  k = constrain(k, 0.0f, 1.0f);
  return RgbwColor(uint8_t(c.R * k), uint8_t(c.G * k), uint8_t(c.B * k), uint8_t(c.W * k));
}

static float pulse(uint32_t now, uint32_t periodMs) {
  float ph = (now % periodMs) / float(periodMs);
  return 0.5f - 0.5f * cosf(ph * 2 * PI);  // 0..1..0
}

// Show the frame, dimmed evenly if it would draw more than the strip's share of the supply.
static void showLimited() {
  uint8_t* px = strip.getPixels();
  float k = philco::ledPowerScale(px, strip.numPixels(), LED_BUDGET_MA);
  if (k < 1.0f)
    for (uint32_t i = 0; i < strip.numPixels() * 4u; i++) px[i] = uint8_t(px[i] * k);
  strip.show();
}

static void fill(uint16_t first, uint16_t count, const RgbwColor& c) {
  uint32_t packed = Adafruit_NeoPixel::Color(c.R, c.G, c.B, c.W);
  for (uint16_t i = first; i < first + count && i < totalN(); i++) strip.setPixelColor(phys(i), packed);
}

void setLayout(uint16_t sw, uint16_t am, uint16_t drawer, uint16_t back, uint8_t reversed) {
  revMask = reversed & 15;
  swN = sw;
  amN = am;
  drN = drawer;
  bkN = back;
  strip.clear();
  strip.show();                      // blank the old length first
  strip.updateLength(totalN() ? totalN() : 1);
  strip.clear();
  strip.show();
}

void begin() {
  strip.begin();
  setLayout(state.ledSw, state.ledAm, state.ledDrawer, state.ledBack, state.ledRev);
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
  if (level > 0) fill((uint16_t)(swN + amN), drN, scale(unpack(state.ledColor[colorMode()][1]), level * state.drawerBright / 255.0f));
}

// Back-wall glow: leftover strip on the back of the cabinet, washing the wall behind it. Its
// own color and effect; lit while the radio is on (or always, if set), fading in and out.
// Off in the Classic scene, on in most of the others.
static philco::FxState fxBack;
static void drawBack(uint32_t now) {
  static float level = 0;
  static uint32_t last = 0;
  bool want = bkN && state.backLight && (state.power || state.backAlways);
  float dt = (now - last) / 1000.0f;
  last = now;
  level += (want ? 1 : -1) * dt / (want ? 1.0f : 1.5f);  // up in 1 s, down in 1.5 s
  level = level < 0 ? 0 : level > 1 ? 1 : level;
  if (level <= 0) return;
  uint16_t n = bkN > LED_MAX ? LED_MAX : bkN;
  float amount = state.backFxAmt / 100.0f;
  philco::renderFx((philco::LightFx)state.backFx, amount, state.backFxSpeed / 100.0f, now, music::features(), fxBack, n, fxPx);
  float k = level * state.backBright / 255.0f;
  uint16_t first = swN + amN + drN;
  for (uint16_t i = 0; i < n; i++) {
    RgbwColor c = unpack(state.backColor);
    philco::hueRotate(c.R, c.G, c.B, fxPx[i].hueShift);
    if (fxPx[i].hue >= 0) {
      uint8_t r, g, b;
      philco::hueColor(fxPx[i].hue, r, g, b);
      c = RgbwColor(c.R + (r - c.R) * amount, c.G + (g - c.G) * amount, c.B + (b - c.B) * amount, c.W * (1 - amount));
    }
    fill(first + i, 1, scale(c, k * fxPx[i].k));
  }
}

// Warnings blink just the two ends of each scale, over whatever the dial is showing:
// blue while Bluetooth is pairing, red while the network (Wi-Fi or the WiiM) can't be reached.
static void drawWarnings(uint32_t now) {
  RgbwColor c(0, 0, 0, 0);
  if (state.pairing) {
    if (now % 1000 >= 500) return;   // 0.5 s on, 0.5 s off
    c = RgbwColor(0, 40, 255, 0);
  } else if (!state.netOk) {
    if (now % 2000 >= 1000) return;  // slower: 1 s on, 1 s off
    c = RgbwColor(255, 0, 0, 0);
  } else {
    return;
  }
  const uint16_t first[2] = {0, swN}, count[2] = {swN, amN};
  for (int z = 0; z < 2; z++) {
    if (!count[z]) continue;
    fill(first[z], 1, c);
    fill(first[z] + count[z] - 1, 1, c);
  }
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
      case Leds::White: fill(0, totalN(), WARM); break;
      case Leds::Red: fill(0, totalN(), RgbwColor(255, 0, 0, 0)); break;
      case Leds::Green: fill(0, totalN(), RgbwColor(0, 255, 0, 0)); break;
      case Leds::Blue: fill(0, totalN(), RgbwColor(0, 0, 255, 0)); break;
      case Leds::SwZone: fill(0, swN, WARM); break;
      case Leds::AmZone: fill(swN, amN, WARM); break;
      case Leds::Chase: {  // one LED at a time, left to right through each zone: checks count and direction
        uint16_t i = totalN() ? (now / 150) % totalN() : 0;
        fill(i, 1, RgbwColor(255, 60, 0, 120));
        break;
      }
    }
    showLimited();
    return;
  }

  if (!state.power) {
    // Radio off: the dial stays lit in the "Radio off" dial color, if one is set (default off).
    drawDial(bright, now);
    drawDrawer(now);
    drawBack(now);
    showLimited();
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
      if (state.band == Band::AM) fill(swN, amN, c);
      else if (state.band == Band::SW) fill(0, swN, c);
      else fill(0, (uint16_t)(swN + amN), c);
    } else {
      drawDial(k, now);
    }
  } else {
    // Phono, Bluetooth, USB, network library, other internet radio: their own color and effect.
    drawDial(bright * boost, now);
  }
  drawWarnings(now);
  drawDrawer(now);
  drawBack(now);
  showLimited();
}

}  // namespace lights
