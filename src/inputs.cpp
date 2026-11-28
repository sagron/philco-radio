#include "inputs.h"

#include <Adafruit_MCP23X17.h>
#include <ESP32Encoder.h>

#include "config.h"

using philco::ButtonEvent;
using philco::TapHold;

namespace inputs {

static Adafruit_MCP23X17 mcp;
static bool mcpOk = false;
static ESP32Encoder enc[KNOB_COUNT];
static int64_t lastCount[KNOB_COUNT];
static volatile uint16_t lastGpio = 0xFFFF;  // all released (pulled up)

static const uint8_t BTN_PINS[BTN_COUNT] = {MCP_BTN_POWER,    MCP_BTN_AM,        MCP_BTN_SW,
                                            MCP_BTN_FM,       MCP_BTN_PHONO,     MCP_ENC_VOL_PUSH,
                                            MCP_ENC_TREB_PUSH, MCP_ENC_BASS_PUSH, MCP_ENC_TUNE_PUSH};

// Hold thresholds per button (see plan: Controls).
static TapHold buttons[BTN_COUNT] = {
    TapHold(10000, 0, BUTTON_DEBOUNCE_MS),  // Power: hold 10 s = restart
    TapHold(1500, 0, BUTTON_DEBOUNCE_MS),   // AM: hold = save favorite
    TapHold(1500, 0, BUTTON_DEBOUNCE_MS),   // SW
    TapHold(1500, 0, BUTTON_DEBOUNCE_MS),   // FM
    TapHold(2000, 0, BUTTON_DEBOUNCE_MS),   // Phono: hold 2 s = My music
    TapHold(3000, 0, BUTTON_DEBOUNCE_MS),   // Volume push: hold 3 s = BT pairing
    TapHold(0, 0, BUTTON_DEBOUNCE_MS),      // Treble push: held state used for profile select
    TapHold(0, 0, BUTTON_DEBOUNCE_MS),      // Bass push
    TapHold(0, 0, BUTTON_DEBOUNCE_MS),      // Tune push
};
static TapHold drawer(0, 0, 50);
static bool drawerWasOpen = false;

bool begin() {
  ESP32Encoder::useInternalWeakPullResistors = puType::up;
  const int pins[KNOB_COUNT][2] = {{PIN_ENC_VOL_A, PIN_ENC_VOL_B},
                                   {PIN_ENC_TREB_A, PIN_ENC_TREB_B},
                                   {PIN_ENC_BASS_A, PIN_ENC_BASS_B},
                                   {PIN_ENC_TUNE_A, PIN_ENC_TUNE_B}};
  for (int i = 0; i < KNOB_COUNT; i++) {
    enc[i].attachFullQuad(pins[i][0], pins[i][1]);
    enc[i].setFilter(1023);  // glitch filter for noisy old wiring
    enc[i].clearCount();
    lastCount[i] = 0;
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
  // EC11 encoders give 4 counts per detent in full-quad mode.
  for (int i = 0; i < KNOB_COUNT; i++) {
    int64_t c = enc[i].getCount();
    int64_t d = (c - lastCount[i]) / 4;
    if (d != 0) {
      lastCount[i] += d * 4;
      ev.knob[i] = (int)d;
    }
  }

  if (!mcpOk) return;
  uint16_t g = mcp.readGPIOAB();
  lastGpio = g;
  for (int i = 0; i < BTN_COUNT; i++) {
    bool pressed = !(g & (1u << BTN_PINS[i]));  // active low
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

bool isDown(Btn b) { return buttons[static_cast<int>(b)].isDown(); }

bool homeSwitchClosed() {
  if (!mcpOk) return false;
  return !(mcp.digitalRead(MCP_HOME_SWITCH));
}

bool drawerOpen() { return drawerWasOpen; }

}  // namespace inputs
