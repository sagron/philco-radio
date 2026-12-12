#include "inputs.h"

#include <Adafruit_MCP23X17.h>

#include "config.h"
#include "knobs.h"
#include "quad_encoder.h"

using shantyman::ButtonEvent;
using shantyman::KnobType;
using shantyman::TapHold;
using shantyman::WireSrc;

namespace inputs {

static Adafruit_MCP23X17 mcp;
static bool mcpOk = false;
static QuadEncoder enc[KNOB_COUNT];
static bool encOn[KNOB_COUNT] = {false};
static int32_t lastCount[KNOB_COUNT];
static int8_t encDir[KNOB_COUNT] = {1, 1, 1, 1};
static int8_t potPin[KNOB_COUNT] = {-1, -1, -1, -1};
static bool potRev[KNOB_COUNT] = {false};
static shantyman::PotFilter potF[KNOB_COUNT];
static uint32_t lastPot = 0;
static volatile uint16_t lastGpio = 0xFFFF;  // all released (pulled up)

// Where each button (keys 0-7, then knob pushes) is read: an expander pin, a controller pin, or nowhere.
static WireSrc src[BTN_COUNT];
static int8_t pin[BTN_COUNT];
static const uint8_t PUSH_PINS[KNOB_COUNT] = {MCP_ENC_VOL_PUSH, MCP_ENC_TREB_PUSH, MCP_ENC_BASS_PUSH, MCP_ENC_TUNE_PUSH};
static const int DEFAULT_ENC[KNOB_COUNT][2] = {{PIN_ENC_VOL_A, PIN_ENC_VOL_B},
                                               {PIN_ENC_TREB_A, PIN_ENC_TREB_B},
                                               {PIN_ENC_BASS_A, PIN_ENC_BASS_B},
                                               {PIN_ENC_TUNE_A, PIN_ENC_TUNE_B}};

// Hold thresholds are set from the control map (panel.cpp); none until then.
static TapHold buttons[BTN_COUNT] = {
    TapHold(0, 0, BUTTON_DEBOUNCE_MS), TapHold(0, 0, BUTTON_DEBOUNCE_MS), TapHold(0, 0, BUTTON_DEBOUNCE_MS),
    TapHold(0, 0, BUTTON_DEBOUNCE_MS), TapHold(0, 0, BUTTON_DEBOUNCE_MS), TapHold(0, 0, BUTTON_DEBOUNCE_MS),
    TapHold(0, 0, BUTTON_DEBOUNCE_MS), TapHold(0, 0, BUTTON_DEBOUNCE_MS), TapHold(0, 0, BUTTON_DEBOUNCE_MS),
    TapHold(0, 0, BUTTON_DEBOUNCE_MS), TapHold(0, 0, BUTTON_DEBOUNCE_MS), TapHold(0, 0, BUTTON_DEBOUNCE_MS),
};
static_assert(BTN_COUNT == 12, "one TapHold per button");
static TapHold drawer(0, 0, 50);
static bool drawerWasOpen = false;
// Expander pins no control may be read from: GPA7 and GPB7 (7 and 15) are output-only on the
// MCP23017 (Microchip's datasheet, rev D, 2022: as inputs they can upset the I2C bus), and others
// taken by the outage wiring (the mains sense).
static uint16_t expTaken = (1u << 7) | (1u << 15);
static bool expOutput(int p) { return p == 7 || p == 15; }

// Pins that already do something else on this board: never let the app claim them.
static bool reserved(int p) {
  const int used[] = {PIN_I2C_SDA, PIN_I2C_SCL, PIN_MCP_INT, PIN_STEP, PIN_DIR, PIN_STEPPER_EN, PIN_LED_DATA, PIN_I2S_MCLK,
                      PIN_I2S_BCK, PIN_I2S_LRCK, PIN_I2S_DIN, PIN_IOT_RELAY, PIN_SUB_RELAY, PIN_SI4732_RESET, PIN_INPUT_RELAY,
                      PIN_WX_RESET, PIN_WX_AUDIO, PIN_WX_ROUTE, PIN_WX_CLOCK};
  for (int u : used) if (u == p) return true;
  if ((p >= 14 && p <= 19) || p == 54) return true;  // the onboard Wi-Fi chip (ESP32-C6) link
  if (p <= 1 || (p >= 9 && p <= 13) || p == 53) return true;  // the RTC crystal; the onboard codec and its amp
  if (p >= 36 && p <= 45) return true;  // 36 a boot strap pin (the Si4743's clock, or the SDR's DAC); USB serial; the SD card and its power
#if defined(SHANTYMAN_SDR) && SHANTYMAN_SDR
  if (p == PIN_WX_DAC_BCK || p == PIN_WX_DAC_WS || p == PIN_WX_DAC_DOUT) return true;  // the SDR's DAC
#endif
  if ((p >= 28 && p <= 31) || p == 34 || (p >= 49 && p <= 52)) return true;  // the Ethernet port (35 is BOOT, below)
  if (p == PIN_RECOVERY_BTN) return true;             // BOOT: admin password recovery
  return p < 0 || p > 54;
}

static int encPins[KNOB_COUNT][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
static int irPin = -1;  // the remote's receiver (ir.cpp reads it)

bool begin() {
  for (int i = 0; i < BTN_COUNT; i++) { src[i] = WireSrc::Expander; pin[i] = i < KEY_COUNT ? MCP_KEY_FIRST + i : PUSH_PINS[i - KEY_COUNT]; }
  mcpOk = mcp.begin_I2C(MCP23017_ADDR, &Wire);
  if (mcpOk) {
    for (uint8_t p = 0; p < 16; p++) {
      if (expOutput(p)) {  // driven low unless something switches them (the outage amp on 15)
        mcp.pinMode(p, OUTPUT);
        mcp.digitalWrite(p, LOW);
      } else {
        mcp.pinMode(p, INPUT_PULLUP);
      }
    }
  } else {
    log_e("MCP23017 not found at 0x%02X", MCP23017_ADDR);
  }
  return mcpOk;
}

void configure(const shantyman::ControlMap& m) {
  irPin = reserved(m.irPin) ? -1 : m.irPin;
  for (int k = 0; k < KEY_COUNT; k++) {
    const auto& w = m.keyWire[k];
    src[k] = w.src;
    pin[k] = w.src == WireSrc::Expander ? (w.pin >= 0 && w.pin < 16 ? w.pin : MCP_KEY_FIRST + k) : w.pin;
    if (src[k] == WireSrc::Expander && k < m.keyCount && expOutput(pin[k]))
      log_w("inputs: key %d is on expander pin %d, which can't be an input on the MCP23017 (GPA7/GPB7); wire it to another pin", k, pin[k]);
  }
  for (int i = 0; i < KNOB_COUNT; i++) {
    const auto& w = m.knobWire[i];
    int b = pushBtn(i);
    src[b] = w.push;
    pin[b] = w.push == WireSrc::Expander ? (w.pushPin >= 0 && w.pushPin < 16 ? w.pushPin : PUSH_PINS[i]) : w.pushPin;
    encDir[i] = w.reversed ? -1 : 1;
    potRev[i] = w.reversed;
    if (w.type == KnobType::Pot) {
      if (!reserved(w.a)) { potPin[i] = w.a; pinMode(w.a, INPUT); }
      continue;
    }
    if (w.type == KnobType::None || knobs::present(i)) continue;  // a haptic knob reports its own turns
    int a = w.a >= 0 ? w.a : DEFAULT_ENC[i][0], bb = w.b >= 0 ? w.b : DEFAULT_ENC[i][1];
    if (a < 0 || bb < 0 || reserved(a) || reserved(bb) || a > 31 || bb > 31) continue;  // the decoder needs GPIO 0-31
    enc[i].begin(a, bb);
    encPins[i][0] = a;
    encPins[i][1] = bb;
    encOn[i] = true;
    lastCount[i] = enc[i].count();
  }
  for (int i = 0; i < BTN_COUNT; i++)
    if (src[i] == WireSrc::Gpio) {
      if (reserved(pin[i])) src[i] = WireSrc::None;
      else pinMode(pin[i], INPUT_PULLUP);
    }
}

bool pinReserved(int p) { return reserved(p); }

bool pinBusy(int p) {
  if (reserved(p) || p == irPin) return true;
  for (int i = 0; i < KNOB_COUNT; i++)
    if (potPin[i] == p || (encOn[i] && (encPins[i][0] == p || encPins[i][1] == p))) return true;
  for (int i = 0; i < BTN_COUNT; i++)
    if (src[i] == WireSrc::Gpio && pin[i] == p) return true;
  return false;
}

bool isPot(int knob) { return knob >= 0 && knob < KNOB_COUNT && potPin[knob] >= 0; }

void poll(uint32_t now, InputEvents& ev) {
  // Haptic knobs report their own clicks and push; the rest are EC11 encoders or pots.
  int hDelta[KNOB_COUNT];
  bool hPressed[KNOB_COUNT];
  knobs::poll(now, hDelta, hPressed);
  for (int i = 0; i < KNOB_COUNT; i++)
    if (knobs::present(i)) ev.knob[i] = hDelta[i];
  // EC11 encoders give 4 counts per detent.
  for (int i = 0; i < KNOB_COUNT; i++) {
    if (knobs::present(i) || !encOn[i]) continue;
    int32_t c = enc[i].count();
    int32_t d = (c - lastCount[i]) / 4;
    if (d != 0) {
      lastCount[i] += d * 4;
      ev.knob[i] = (int)d * encDir[i];
    }
  }
  // Sliders and pots: read 50 times a second, reported only when really moved.
  if (now - lastPot >= 20) {
    lastPot = now;
    for (int i = 0; i < KNOB_COUNT; i++) {
      if (potPin[i] < 0) continue;
      int raw = analogRead(potPin[i]);
      if (potRev[i]) raw = 4095 - raw;
      ev.pot[i] = potF[i].update(raw, 4095);
    }
  }

  // Haptic knob pushes work even without the MCP23017.
  for (int i = 0; i < KNOB_COUNT; i++)
    if (knobs::present(i)) ev.btn[pushBtn(i)] = buttons[pushBtn(i)].update(hPressed[i], now);
  uint16_t g = 0xFFFF;
  if (mcpOk) { g = mcp.readGPIOAB(); lastGpio = g; }
  for (int i = 0; i < BTN_COUNT; i++) {
    if (i >= KEY_COUNT && knobs::present(i - KEY_COUNT)) continue;
    bool pressed;
    if (src[i] == WireSrc::Gpio) pressed = digitalRead(pin[i]) == LOW;  // to ground, pulled up
    else if (src[i] == WireSrc::Expander && mcpOk && !(expTaken & (1u << pin[i]))) pressed = !(g & (1u << pin[i]));
    else continue;
    ev.btn[i] = buttons[i].update(pressed, now);
  }
  if (!mcpOk) return;
  // Drawer switch is closed (low) when the drawer is shut.
  bool open = (g & (1u << MCP_DRAWER_SWITCH)) != 0;
  drawer.update(open, now);
  bool stableOpen = drawer.isDown();
  if (stableOpen != drawerWasOpen) {
    drawerWasOpen = stableOpen;
    (stableOpen ? ev.drawerOpened : ev.drawerClosed) = true;
  }
}

bool ok() { return mcpOk; }

void reserveExpander(int p) {
  if (p < 0 || p > 15) return;
  expTaken |= 1u << p;
  for (int i = 0; i < BTN_COUNT; i++)
    if (src[i] == WireSrc::Expander && pin[i] == p) log_w("inputs: button %d is wired to expander pin %d, which the outage wiring uses; it's ignored", i, p);
}

bool expanderBits(uint16_t& bits) {
  bits = lastGpio;
  return mcpOk;
}

bool readExpanderNow(uint16_t& bits) {
  if (!mcpOk) return false;
  bits = mcp.readGPIOAB();
  lastGpio = bits;
  return true;
}

void expanderWrite(int p, bool high) {
  if (!mcpOk || p < 0 || p > 15) return;
  if (!expOutput(p)) mcp.pinMode(p, OUTPUT);
  mcp.digitalWrite(p, high ? HIGH : LOW);
}

bool isDown(int btn) { return btn >= 0 && btn < BTN_COUNT && buttons[btn].isDown(); }
void setHoldMs(int btn, uint32_t ms) {
  if (btn >= 0 && btn < BTN_COUNT) buttons[btn].setHoldMs(ms);
}

bool homeSwitchClosed() {
  if (!mcpOk) return false;
  return !(mcp.digitalRead(MCP_HOME_SWITCH));
}

bool drawerOpen() { return drawerWasOpen; }

}  // namespace inputs
