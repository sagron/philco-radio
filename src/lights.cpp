#include "wxalerts.h"
#include "lights.h"

#include "inputs.h"

#include <Adafruit_NeoPixel.h>

#include "app_state.h"
#include "config.h"
#include "light_fx.h"
#include "led_layout.h"
#include "led_power.h"
#include "music_in.h"
#include "outage.h"
#include "outage_logic.h"
#include "selftest.h"

using shantyman::Band;

namespace lights {

// Data lines: the main chain on PIN_LED_DATA (SK6812 RGBW, GRBW byte order, 800 kHz) and up to
// five more pins for light zones wired on their own, each RGBW or 3-color (GRB). The library drives
// them one after another through one RMT channel (it re-targets the pin each show), so any number
// of lines takes about as long as one chain of the same length (LED_MAX in all keeps a frame
// inside 20 ms), and the other RMT channels stay free (an IR receiver needs one).
using shantyman::LED_CHAINS;
static Adafruit_NeoPixel chains[LED_CHAINS];
static int8_t chainPin[LED_CHAINS] = {PIN_LED_DATA, -1, -1, -1, -1, -1};
static bool chainRgb[LED_CHAINS] = {};
static int chainCount = 1;
// Zone sizes, set from the app; config.h gives the defaults. In logical order
// (lib/core/led_layout.h): the shortwave scale, the broadcast (AM) scale, the drawer light, then
// the owner's light zones. Each frame is drawn into `frame` in that order, then sent out per line.
static shantyman::LedLayout layout;
static uint16_t &swN = layout.n[shantyman::ZoneSw], &amN = layout.n[shantyman::ZoneAm], &drN = layout.n[shantyman::ZoneDrawer];
static uint16_t totalN() { return layout.total(); }
static uint32_t frame[LED_MAX];  // 0xRRGGBBWW per LED, logical order
static void clearFrame() { memset(frame, 0, sizeof frame); }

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
static shantyman::FxPixel fxPx[LED_MAX];
static void drawScale(uint16_t first, uint16_t count, int mode, float k, shantyman::FxState& st, uint32_t now,
                      const shantyman::MusicFeatures& m) {
  if (count > LED_MAX) count = LED_MAX;
  float amount = state.ledFxAmt[mode] / 100.0f;
  shantyman::renderFx((shantyman::LightFx)state.ledFx[mode], amount, state.ledFxSpeed[mode] / 100.0f, now, m, st,
                   count, fxPx);
  for (uint16_t i = 0; i < count; i++) {
    RgbwColor c = unpack(state.ledColor[mode][0]);
    shantyman::hueRotate(c.R, c.G, c.B, fxPx[i].hueShift);
    if (fxPx[i].hue >= 0) {  // rainbows: strength blends from the mode's color to full color
      uint8_t r, g, b;
      shantyman::hueColor(fxPx[i].hue, r, g, b);
      c = RgbwColor(c.R + (r - c.R) * amount, c.G + (g - c.G) * amount, c.B + (b - c.B) * amount, c.W * (1 - amount));
    }
    fill(first + i, 1, scale(c, k * fxPx[i].k));
  }
}

// The dial for the current mode: AM and shortwave light their own scale, the rest both.
// Each scale runs the effect on its own, so a VU meter or spectrum spans each scale.
static shantyman::FxState fxSw, fxAm;
static void drawDial(float k, uint32_t now) {
  shantyman::MusicFeatures m = music::features();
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

// Send the frame out on every data line, dimmed evenly if all of them together would draw more
// than the LEDs' share of the supply. A 3-color strip shows warm white as a mix of its colors.
static uint8_t sat(int v) { return v > 255 ? 255 : (uint8_t)v; }
static uint32_t lastMa = 0;
uint32_t stripMa() { return lastMa; }
static void showLimited() {
  for (int c = 0; c < chainCount; c++) chains[c].clear();
  uint16_t n = totalN() < LED_MAX ? totalN() : LED_MAX;
  for (uint16_t i = 0; i < n; i++) {
    uint8_t c;
    uint16_t pos;
    if (!frame[i] || !layout.place(i, c, pos) || c >= chainCount) continue;
    RgbwColor v = unpack(frame[i]);
    if (chainRgb[c])
      chains[c].setPixelColor(pos, sat(v.R + v.W), sat(v.G + v.W * 3 / 4), sat(v.B + v.W * 9 / 20));
    else
      chains[c].setPixelColor(pos, v.R, v.G, v.B, v.W);
  }
  uint32_t ma = 0, idle = 0;
  for (int c = 0; c < chainCount; c++) {
    ma += shantyman::ledCurrentMa(chains[c].getPixels(), chains[c].numPixels(), chainRgb[c] ? 3 : 4);
    idle += chains[c].numPixels();  // ~1 mA each, lit or not
  }
  // On the cabinet battery the strip gets far less (a steady glow needs little; flashes are held to it).
  const uint32_t budget = outage::active() ? OUTAGE_LED_BUDGET_MA : LED_BUDGET_MA;
  float k = ma <= budget || ma <= idle ? 1.0f : budget <= idle ? 0.0f : float(budget - idle) / float(ma - idle);
  lastMa = k < 1.0f ? (budget > idle ? budget : idle) : ma;
  int last = -1;
  for (int c = 0; c < chainCount; c++) {
    if (!chains[c].numPixels()) continue;
    if (k < 1.0f) {
      uint8_t* px = chains[c].getPixels();
      for (uint32_t i = 0; i < chains[c].numPixels() * (chainRgb[c] ? 3u : 4u); i++) px[i] = uint8_t(px[i] * k);
    }
    chains[c].show();
    last = c;
  }
  // The library lets go of a line's pin when it moves on to the next one, leaving it floating;
  // hold those low (the idle level) so a long run to a strip can't pick up noise as data.
  for (int c = 0; c < chainCount && chainCount > 1; c++)
    if (c != last && chainPin[c] >= 0) {
      pinMode(chainPin[c], OUTPUT);
      digitalWrite(chainPin[c], LOW);
    }
}

static void fill(uint16_t first, uint16_t count, const RgbwColor& c) {
  uint32_t packed = uint32_t(c.R) << 24 | uint32_t(c.G) << 16 | uint32_t(c.B) << 8 | c.W;
  uint16_t end = totalN() < LED_MAX ? totalN() : LED_MAX;
  for (uint16_t i = first; i < first + count && i < end; i++) frame[i] = packed;
}

static bool lampOn[AMB_COUNT] = {};
static bool chainsBegun = false;
void applyLayout() {
  // Blank every line at its old length first, so LEDs past a shortened end don't stay lit.
  if (chainsBegun)
    for (int c = 0; c < chainCount; c++) { chains[c].clear(); chains[c].show(); }
  layout.n[shantyman::ZoneSw] = state.ledSw;
  layout.n[shantyman::ZoneAm] = state.ledAm;
  layout.n[shantyman::ZoneDrawer] = state.ledDrawer;
  layout.rev = state.ledRev & 0x07;
  int8_t pinOf[LED_CHAINS] = {PIN_LED_DATA, -1, -1, -1, -1, -1};
  bool rgbOf[LED_CHAINS] = {};
  int count = 1;
  for (int a = 0; a < AMB_COUNT; a++) {
    const AmbientLight& L = state.amb[a];
    int z = shantyman::ZoneFirstLight + a;
    layout.n[z] = state.ambLeds(a);
    layout.chain[z] = 0;
    if (L.rev) layout.rev |= 1u << z;
    // A strip on its own pin: the line already on that pin, or a new one. A pin that something else
    // uses, or a sixth line, leaves the zone dark rather than shifting the main chain.
    if (layout.n[z] && L.dataPin >= 0 && L.dataPin != PIN_LED_DATA) {
      int c = 1;
      while (c < count && pinOf[c] != L.dataPin) c++;
      bool clash = inputs::pinBusy(L.dataPin);
      for (int b = 0; b < AMB_COUNT; b++)
        if (state.amb[b].used && state.amb[b].out == AmbOut::Lamp && state.amb[b].pin == L.dataPin) clash = true;
      if (clash || c >= LED_CHAINS) { layout.n[z] = 0; continue; }
      if (c == count) { pinOf[c] = L.dataPin; rgbOf[c] = L.rgb; count++; }
      layout.chain[z] = c;
    }
  }
  // Lines that move or go away let go of their old pin.
  for (int c = 1; c < LED_CHAINS; c++)
    if (chainPin[c] >= 0 && (c >= count || chainPin[c] != pinOf[c])) {
      chains[c].updateLength(0);
      pinMode(chainPin[c], INPUT);
      chainPin[c] = -1;
    }
  // Lamps: a PWM output on their pin (5 kHz, 10 bits), set up once.
  for (int a = 0; a < AMB_COUNT; a++) {
    const AmbientLight& L = state.amb[a];
    if (L.used && L.out == AmbOut::Lamp && L.pin >= 0 && !inputs::pinBusy(L.pin) && !lampOn[a]) lampOn[a] = ledcAttach(L.pin, 5000, 10);
  }
  for (int c = 0; c < count; c++) {
    chains[c].updateType((rgbOf[c] ? NEO_GRB : NEO_GRBW) + NEO_KHZ800);
    uint16_t len = layout.chainLength(c);
    chains[c].updateLength(len ? len : (c == 0 ? 1 : 0));
    if (chainPin[c] != pinOf[c] || !chainsBegun) {
      chains[c].setPin(pinOf[c]);
      chains[c].begin();
    }
    chainPin[c] = pinOf[c];
    chainRgb[c] = rgbOf[c];
    chains[c].clear();
    chains[c].show();
  }
  chainCount = count;
  chainsBegun = true;
}

void begin() {
  applyLayout();
}

void linesJson(JsonArray a) {
  for (int c = 0; c < chainCount; c++) {
    JsonObject o = a.add<JsonObject>();
    o["pin"] = chainPin[c];
    o["leds"] = layout.chainLength(c);
    if (chainRgb[c]) o["rgb"] = true;
  }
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

// Light zones (src/ambient.h): each has its own color, effect and brightness, lit when switched on in
// the look showing (the radio's on look or its off look), fading in and out. Off in the Classic
// scene, on in most of the others.
// A strip zone draws in its own direction wherever it is wired; a lamp follows the effect's level.
static shantyman::FxState fxAmb[AMB_COUNT];
static void drawAmbient(int a, uint32_t now) {
  static float level[AMB_COUNT] = {};
  static uint32_t last[AMB_COUNT] = {};
  const AmbientLight& L = state.amb[a];
  bool lamp = L.used && L.out == AmbOut::Lamp && lampOn[a];
  uint16_t n = lamp ? 1 : layout.n[shantyman::ZoneFirstLight + a];  // 0 if its pin couldn't be used
  uint16_t first = layout.start(shantyman::ZoneFirstLight + a);
  bool want = L.fitted() && n && L.on;
  float dt = (now - last[a]) / 1000.0f;
  last[a] = now;
  level[a] += (want ? 1 : -1) * dt / (want ? 1.0f : 1.5f);  // up in 1 s, down in 1.5 s
  level[a] = level[a] < 0 ? 0 : level[a] > 1 ? 1 : level[a];
  if (level[a] <= 0) { if (lamp) ledcWrite(L.pin, 0); return; }
  if (n > LED_MAX) n = LED_MAX;
  float amount = L.amt / 100.0f;
  shantyman::renderFx((shantyman::LightFx)L.fx, amount, L.spd / 100.0f, now, music::features(), fxAmb[a], n, fxPx);
  float k = level[a] * L.bright / 255.0f;
  if (lamp) {  // one dimmable lamp: its brightness follows the effect (a beat pulse, a breathe...)
    float duty = constrain(k * fxPx[0].k, 0.0f, 1.0f);
    ledcWrite(L.pin, (uint32_t)(duty * duty * 1023));  // squared: even steps to the eye
    return;
  }
  for (uint16_t i = 0; i < n; i++) {
    RgbwColor c = unpack(L.color);
    shantyman::hueRotate(c.R, c.G, c.B, fxPx[i].hueShift);
    if (fxPx[i].hue >= 0) {
      uint8_t r, g, b;
      shantyman::hueColor(fxPx[i].hue, r, g, b);
      c = RgbwColor(c.R + (r - c.R) * amount, c.G + (g - c.G) * amount, c.B + (b - c.B) * amount, c.W * (1 - amount));
    }
    fill(first + i, 1, scale(c, k * fxPx[i].k));
  }
}

// A power cut (src/outage.cpp): steady warm white, the back-wall glow lighting the room off the wall
// and the dial very dim so the radio reads as alive, stepped down as the battery runs low. Only
// the strip zones on the main data line are on the battery (lamps and lines on their own pins
// aren't). With the light off: a faint blink at the dial's ends every 10 s, if set, so the radio
// can be found in the dark; with the battery low, one slow amber breath on the dial a minute.
static bool glowZone(int a) {
  const AmbientLight& L = state.amb[a];
  int z = shantyman::ZoneFirstLight + a;
  return L.fitted() && !(L.used && L.out == AmbOut::Lamp) && layout.chain[z] == 0 && layout.n[z];
}

void emergencyLights(bool& dial, bool& glow) {
  dial = swN + amN > 0;
  glow = false;
  for (int a = 0; a < AMB_COUNT; a++) glow = glow || glowZone(a);
}

static void drawOutage(uint32_t now) {
  shantyman::OutageScene sc = outage::scene();
  if (sc.dial > 0) fill(0, (uint16_t)(swN + amN), scale(WARM, sc.dial));
  if (sc.back > 0)
    for (int a = 0; a < AMB_COUNT; a++) {
      if (!glowZone(a)) continue;
      int z = shantyman::ZoneFirstLight + a;
      fill(layout.start(z), layout.n[z], scale(WARM, sc.back));
    }
  if (outage::lowBattery()) {
    float b = shantyman::lowBatteryBreath(now);
    if (b > 0) fill(0, (uint16_t)(swN + amN), scale(RgbwColor(255, 90, 0, 0), 0.12f * b));
  }
  if (sc.dial <= 0 && sc.back <= 0 && outage::locator() && shantyman::locatorBlink(now)) {
    const uint16_t first[2] = {0, swN}, count[2] = {swN, amN};
    for (int z = 0; z < 2; z++)
      if (count[z]) {
        fill(first[z], 1, scale(WARM, 0.06f));
        fill(first[z] + count[z] - 1, 1, scale(WARM, 0.06f));
      }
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
  clearFrame();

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

  {  // A weather alert set to flash: every light blinks red (warnings) or amber, radio on or off.
    bool warning = true;
    if (wxalerts::flashing(now, warning)) {
      // Slower on the battery: it draws only while lit, and the light between flashes still shows the way.
      if ((now / (outage::active() ? 900 : 450)) % 2) fill(0, totalN(), warning ? RgbwColor(255, 0, 0, 0) : RgbwColor(255, 110, 0, 0));
      else if (outage::active()) drawOutage(now);
      showLimited();
      return;
    }
  }

  if (outage::active()) {  // the emergency light, whatever the radio's look was
    drawOutage(now);
    showLimited();
    return;
  }

  if (!state.power) {
    // Radio off: the off look. The dial in its "Radio off" color, if one is set (default off).
    drawDial(bright, now);
    drawDrawer(now);
    for (int a = 0; a < AMB_COUNT; a++) drawAmbient(a, now);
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
  for (int a = 0; a < AMB_COUNT; a++) drawAmbient(a, now);
  showLimited();
}

}  // namespace lights
