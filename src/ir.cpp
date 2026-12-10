#include "ir.h"

#include <driver/gpio.h>

#include "ir_decode.h"
#include "moods.h"
#include "panel.h"

namespace web { void broadcast(const String& js); }

namespace ir {

// Edge timings from an interrupt: a frame starts at the first falling edge (the receiver's output
// goes low while it sees the carrier) and ends after 12 ms with no edge. The longest frames in use
// (RC6, some air-conditioner remotes) fit in 200 entries; longer ones are cut and hashed as they are.
static constexpr int CAP = 200;
static constexpr uint32_t END_GAP_US = 12000;
static volatile uint16_t cap[CAP];
static volatile int capN = 0;
static volatile bool started = false;
static volatile uint32_t lastEdge = 0;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static int irPin = -1;

static void IRAM_ATTR onEdge() {
  uint32_t t = micros();
  int level = gpio_get_level((gpio_num_t)irPin);
  portENTER_CRITICAL_ISR(&mux);
  uint32_t d = t - lastEdge;
  lastEdge = t;
  if (!started || d > 2 * END_GAP_US) {  // idle: wait for a mark to begin
    started = level == 0;
    capN = 0;
  } else if (capN < CAP) {
    int i = capN;
    cap[i] = d > 65535 ? 65535 : (uint16_t)d;
    capN = i + 1;
  }
  portEXIT_CRITICAL_ISR(&mux);
}

static shantyman::IrPresses presses;
static bool learning = false;
static std::string lastSeen;
static uint32_t learnUntil = 0;

void begin(int pin) {
  if (pin < 0 || pin > 54) return;
  irPin = pin;
  pinMode(pin, INPUT_PULLUP);  // the receiver's output is open-collector on some modules
  attachInterrupt(digitalPinToInterrupt(pin), onEdge, CHANGE);
}

bool fitted() { return irPin >= 0; }
int pin() { return irPin; }
String lastCode() { return lastSeen.c_str(); }

void learn(bool on) {
  learning = on && fitted();
  learnUntil = millis() + 30000;
  presses = shantyman::IrPresses();
}

static void say(const char* type, const std::string& code) {
  String js = String("{\"type\":\"") + type + "\"" + (code.empty() ? "" : String(",\"code\":\"") + code.c_str() + "\"") + "}";
  web::broadcast(js);
}

// What the remote's button `code` does now (in this mood), and how long its hold takes (0: none).
static int buttonFor(const std::string& code, const shantyman::Binding** tap, const shantyman::Binding** hold) {
  const shantyman::ControlMap& m = panel::map();
  int idx = shantyman::irButton(m, code);
  std::string mood = moods::currentId().c_str();
  *tap = &shantyman::tapFor(m, 'r', idx, mood);
  *hold = &shantyman::holdFor(m, 'r', idx, mood);
  return idx;
}

void poll(uint32_t now, bool act) {
  if (learning && (int32_t)(now - learnUntil) > 0) { learning = false; say("irLearnEnd", ""); }
  if (irPin < 0) return;
  // A button with a hold action, let go before its hold: its tap.
  if (act && !learning && presses.tick(now) == shantyman::IrPresses::Tap) {
    const shantyman::Binding *tap, *hold;
    if (buttonFor(presses.last, &tap, &hold) >= 0) panel::run(*tap);
  }
  uint16_t frame[CAP];
  int n = 0;
  portENTER_CRITICAL(&mux);
  if (started && micros() - lastEdge > END_GAP_US) {
    n = capN;
    for (int i = 0; i < n; i++) frame[i] = cap[i];
    started = false;
    capN = 0;
  }
  portEXIT_CRITICAL(&mux);
  if (!n) return;
  shantyman::IrResult r = shantyman::irDecode(frame, n);
  if (!r.code.empty()) lastSeen = r.code;
  if (!act) return;
  std::string code = r.repeat ? presses.last : r.code;
  const shantyman::Binding *tap, *hold;
  int idx = buttonFor(code, &tap, &hold);
  // While learning, every button acts on its press (that's when it's reported).
  bool holdable = !learning && idx >= 0 && hold->action != shantyman::Action::None;
  uint32_t holdMs = holdable ? shantyman::holdMsFor(hold->action) : 0;
  auto kind = presses.feed(r, now, idx >= 0 && shantyman::actionSteps(tap->action), 450, 150, 200, holdMs);
  if (kind == shantyman::IrPresses::Nothing) return;
  if (learning) {
    if (kind == shantyman::IrPresses::Press) { learning = false; say("irCode", code); }
    return;
  }
  if (idx < 0) return;
  if (kind == shantyman::IrPresses::Hold) panel::run(*hold);
  else panel::run(*tap);  // Press or Repeat
}

}  // namespace ir
