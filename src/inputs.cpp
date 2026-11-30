#include "inputs.h"

#include <Adafruit_MCP23X17.h>

#include "config.h"
#include "knobs.h"
#include "quad_encoder.h"

using shantyman::ButtonEvent;
using shantyman::TapHold;

namespace inputs {

static Adafruit_MCP23X17 mcp;
static bool mcpOk = false;
static QuadEncoder enc[KNOB_COUNT];
static int32_t lastCount[KNOB_COUNT];
static volatile uint16_t lastGpio = 0xFFFF;  // all released (pulled up)

static uint8_t pinOf(int btn) {
  static const uint8_t PUSH_PINS[KNOB_COUNT] = {MCP_ENC_VOL_PUSH, MCP_ENC_TREB_PUSH, MCP_ENC_BASS_PUSH, MCP_ENC_TUNE_PUSH};
  return btn < KEY_COUNT ? MCP_KEY_FIRST + btn : PUSH_PINS[btn - KEY_COUNT];
}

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

bool begin() {
  const int pins[KNOB_COUNT][2] = {{PIN_ENC_VOL_A, PIN_ENC_VOL_B},
                                   {PIN_ENC_TREB_A, PIN_ENC_TREB_B},
                                   {PIN_ENC_BASS_A, PIN_ENC_BASS_B},
                                   {PIN_ENC_TUNE_A, PIN_ENC_TUNE_B}};
  for (int i = 0; i < KNOB_COUNT; i++) {
    if (pins[i][0] < 0) continue;  // no EC11 wired for this knob (haptic knobs only)
    enc[i].begin(pins[i][0], pins[i][1]);
    lastCount[i] = enc[i].count();
  }

  mcpOk = mcp.begin_I2C(MCP23017_ADDR, &Wire);
  if (mcpOk) {
    for (uint8_t p = 0; p < 16; p++) mcp.pinMode(p, INPUT_PULLUP);
  } else {
    log_e("MCP23017 not found at 0x%02X", MCP23017_ADDR);
  }
  return mcpOk;
}

void poll(uint32_t now, InputEvents& ev) {
  // Haptic knobs report their own clicks and push; the rest are EC11 encoders.
  int hDelta[KNOB_COUNT];
  bool hPressed[KNOB_COUNT];
  knobs::poll(now, hDelta, hPressed);
  for (int i = 0; i < KNOB_COUNT; i++)
    if (knobs::present(i)) ev.knob[i] = hDelta[i];
  // EC11 encoders give 4 counts per detent.
  for (int i = 0; i < KNOB_COUNT; i++) {
    if (knobs::present(i)) continue;
    int32_t c = enc[i].count();
    int32_t d = (c - lastCount[i]) / 4;
    if (d != 0) {
      lastCount[i] += d * 4;
      ev.knob[i] = (int)d;
    }
  }

  // Haptic knob pushes work even without the MCP23017.
  for (int i = 0; i < KNOB_COUNT; i++)
    if (knobs::present(i)) ev.btn[pushBtn(i)] = buttons[pushBtn(i)].update(hPressed[i], now);
  if (!mcpOk) return;
  uint16_t g = mcp.readGPIOAB();
  lastGpio = g;
  for (int i = 0; i < BTN_COUNT; i++) {
    if (i >= KEY_COUNT && knobs::present(i - KEY_COUNT)) continue;
    bool pressed = !(g & (1u << pinOf(i)));  // active low
    ev.btn[i] = buttons[i].update(pressed, now);
  }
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
