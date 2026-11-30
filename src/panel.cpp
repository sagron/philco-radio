#include "panel.h"

#include <LittleFS.h>

#include "app_state.h"
#include "commands.h"
#include "knobs.h"
#include "radio.h"

using shantyman::Action;
using shantyman::Band;
using shantyman::Binding;
using shantyman::ButtonEvent;
using shantyman::ControlMap;
using shantyman::HeldTurn;
using shantyman::KnobTurn;

namespace panel {

static ControlMap cm = shantyman::defaultControls();
static bool turnedWhileHeld[KNOB_COUNT] = {false};

const ControlMap& map() { return cm; }

static void applyHolds() {
  for (int k = 0; k < KEY_COUNT; k++)
    inputs::setHoldMs(keyBtn(k), cm.keyHold[k].action == Action::None ? 0 : shantyman::holdMsFor(cm.keyHold[k].action));
  for (int i = 0; i < KNOB_COUNT; i++) {
    Action h = cm.knob[i].hold.action;
    // A knob used for "push and turn" has no hold, so a slow turn never fires one.
    bool none = h == Action::None || cm.knob[i].heldTurn != HeldTurn::None;
    inputs::setHoldMs(pushBtn(i), none ? 0 : shantyman::holdMsFor(h));
  }
}

static void selectBandOrNextFavorite(Band b) {
  if (state.source == Source::Radio && state.band == b && state.power) radio::nextFavorite();
  else radio::selectBand(b);
}

static uint32_t rev = 0;
static void save();

// Hold-to-store: key k now tunes the station on the dial (the original preset keys were set
// by hand behind the panel; this is the modern equivalent).
static void storeStation(int k) {
  if (k < 0 || k >= KEY_COUNT || !state.power || state.source != Source::Radio) return;
  Binding b;
  b.action = Action::Station;
  b.band = state.band;
  b.khz = state.currentKhz();
  cm.keyTap[k] = b;
  save();
  rev++;
  state.profilePulseAt = millis();  // dial flash to confirm
  touchState(false);
}

void run(const Binding& b) { run(b, -1); }

void run(const Binding& b, int key) {
  if (b.action == Action::None) return;
  if (!state.power && !shantyman::actionWakes(b.action)) return;  // e.g. mute while off: nothing
  bool wasOn = state.power;
  auto wake = [&] {
    if (!state.power) cmd::setPower(true);
  };
  switch (b.action) {
    case Action::None:
    case Action::COUNT: break;
    case Action::Power: cmd::setPower(!state.power); break;
    case Action::Restart: ESP.restart(); break;
    case Action::BandAM: wake(); selectBandOrNextFavorite(Band::AM); break;
    case Action::BandSW: wake(); selectBandOrNextFavorite(Band::SW); break;
    case Action::BandFM: wake(); selectBandOrNextFavorite(Band::FM); break;
    case Action::FlipAMFM:
      wake();
      radio::selectBand(wasOn && state.source == Source::Radio && state.band == Band::FM ? Band::AM : Band::FM);
      break;
    case Action::CycleBands: {
      wake();
      Band next = Band::AM;
      if (wasOn && state.source == Source::Radio)
        next = state.band == Band::AM ? Band::SW : state.band == Band::SW ? Band::FM : Band::AM;
      radio::selectBand(next);
      break;
    }
    case Action::Phono: cmd::selectSource(Source::Phono); break;
    case Action::Bluetooth: cmd::selectSource(Source::Bluetooth); break;
    case Action::Usb: cmd::selectSource(Source::Usb); break;
    case Action::Network: cmd::selectSource(Source::Network); break;
    case Action::RadioPhono:
      wake();
      if (wasOn && state.source == Source::Phono) radio::selectBand(state.band);
      else cmd::selectSource(Source::Phono);
      break;
    case Action::StoreStation: storeStation(key); break;
    case Action::Internet: wake(); radio::playInternet(state.internetIdx); break;
    case Action::Music: cmd::selectSource(Source::Usb); break;  // TODO(bench): network library if no drive
    case Action::Favorite:
      if (state.source == Source::Radio) radio::toggleFavorite();
      break;
    case Action::NextFavorite:
      if (state.source == Source::Radio) radio::nextFavorite();
      break;
    case Action::NextStation:
      if (state.source == Source::Radio) radio::nextStation(+1);
      else if (state.source == Source::Internet && !radio::table().internet.empty()) radio::stepInternet(+1, true);
      else if (state.source != Source::Phono) cmd::trackSkip(+1);
      break;
    case Action::PrevStation:
      if (state.source == Source::Radio) radio::nextStation(-1);
      else if (state.source == Source::Internet && !radio::table().internet.empty()) radio::stepInternet(-1, true);
      else if (state.source != Source::Phono) cmd::trackSkip(-1);
      break;
    case Action::Mute: cmd::setMute(!state.muted); break;
    case Action::Pair: wake(); cmd::startPairing(); break;
    case Action::Sleep: {
      int next = state.sleepSet == 0 ? 15 : state.sleepSet == 15 ? 30 : state.sleepSet == 30 ? 60 : 0;
      cmd::setSleep(next);
      break;
    }
    case Action::ResetTreble:
      if (state.profile < profiles.size()) cmd::setTreble(profiles[state.profile].treble);
      break;
    case Action::ResetBass:
      if (state.profile < profiles.size()) cmd::setBass(profiles[state.profile].bass);
      break;
    case Action::Station:
      wake();
      if (state.source != Source::Radio || state.band != b.band) radio::selectBand(b.band);
      radio::tuneTo(b.khz);
      break;
  }
}

static int clicksPast[KNOB_COUNT] = {0};

// Turn-to-off knobs (like the original OFF-ON-TONE control). Returns true if it handled the click.
static bool offAtMinTurn(int i, KnobTurn t, int d) {
  int value, minimum;
  switch (t) {
    case KnobTurn::Volume: value = state.volume; minimum = 0; break;
    case KnobTurn::Treble: value = state.treble; minimum = -10; break;
    case KnobTurn::Bass: value = state.bass; minimum = -10; break;
    default: return false;
  }
  if (!state.power) {
    if (d > 0) cmd::setPower(true);  // the first click up switches it on, like the old switch
    clicksPast[i] = 0;
    return true;
  }
  // A haptic knob's off notch is one firm click of its own; an encoder needs two past the end.
  switch (shantyman::minTurn(value, minimum, d, clicksPast[i], knobs::present(i) ? 1 : 2)) {
    case shantyman::MinTurn::Adjust: return false;
    case shantyman::MinTurn::Wait: return true;
    case shantyman::MinTurn::Off: cmd::setPower(false); return true;
  }
  return false;
}

static void turn(int knob, KnobTurn t, int d) {
  switch (t) {
    case KnobTurn::Volume:
      if (!state.power) {  // turning up wakes the radio (at its last volume); turning down does nothing
        if (d > 0) cmd::setPower(true);
        break;
      }
      cmd::setVolume(state.volume + d * state.volStep);
      break;
    case KnobTurn::Treble:
      if (state.power) cmd::setTreble(state.treble + d);
      break;
    case KnobTurn::Bass:
      if (state.power) cmd::setBass(state.bass + d);
      break;
    case KnobTurn::Band: {
      if (knobs::present(knob)) {  // a haptic band knob has real detents: its position is the band
        if (!state.power) break;
        int p = constrain((int)knobs::position(knob), 0, 2);
        if (state.source != Source::Radio || static_cast<int>(state.band) != p) radio::selectBand(static_cast<Band>(p));
        break;
      }
      // One band per click, however fast it's turned (a detent or two of overshoot is common).
      static uint32_t lastAt = 0;
      if (!state.power || millis() - lastAt < 250) break;
      lastAt = millis();
      int b = static_cast<int>(state.band);
      if (state.source == Source::Radio) b = (b + (d > 0 ? 1 : 2)) % 3;  // AM -> SW -> FM -> AM
      radio::selectBand(static_cast<Band>(b));
      break;
    }
    case KnobTurn::Tune:
      if (!state.power) break;
      if (state.source == Source::Radio) radio::tuneBy(d);
      else if (state.source == Source::Internet && !radio::table().internet.empty()) radio::stepInternet(d > 0 ? 1 : -1, false);
      else if (state.source != Source::Phono) cmd::trackSkip(d);
      break;
    default: break;
  }
}

void handle(const InputEvents& ev) {
  for (int k = 0; k < cm.keyCount && k < KEY_COUNT; k++) {
    ButtonEvent e = ev.btn[keyBtn(k)];
    if (e == ButtonEvent::Tap) run(cm.keyTap[k], k);
    else if (e == ButtonEvent::Hold) run(cm.keyHold[k], k);
  }
  for (int i = 0; i < KNOB_COUNT; i++) {
    const auto& kc = cm.knob[i];
    if (int d = ev.knob[i]) {
      if (kc.heldTurn == HeldTurn::Profile && inputs::isDown(pushBtn(i))) {
        turnedWhileHeld[i] = true;
        int n = (int)profiles.size();
        if (state.power && n) cmd::selectProfile(((int)state.profile + (d > 0 ? 1 : -1) + n) % n);
      } else {
        if (!(kc.offAtMin && offAtMinTurn(i, kc.turn, d))) turn(i, kc.turn, d);
      }
    }
    ButtonEvent e = ev.btn[pushBtn(i)];
    if (e == ButtonEvent::Tap) {
      if (turnedWhileHeld[i]) turnedWhileHeld[i] = false;  // that push was for choosing a profile
      else run(kc.tap);
    } else if (e == ButtonEvent::Hold) {
      run(kc.hold);
    }
  }
  if (ev.drawerOpened && cm.drawerOpensPhono) cmd::selectSource(Source::Phono);
}

// ---------------------------------------------------------------- storage

void toJson(JsonObject o) {
  o["keyCount"] = cm.keyCount;
  JsonArray keys = o["keys"].to<JsonArray>();
  for (int k = 0; k < KEY_COUNT; k++) {
    JsonObject x = keys.add<JsonObject>();
    x["tap"] = shantyman::formatBinding(cm.keyTap[k]);
    x["hold"] = shantyman::formatBinding(cm.keyHold[k]);
  }
  JsonArray knobs = o["knobs"].to<JsonArray>();
  for (int i = 0; i < KNOB_COUNT; i++) {
    JsonObject x = knobs.add<JsonObject>();
    x["turn"] = shantyman::knobTurnName(cm.knob[i].turn);
    x["tap"] = shantyman::formatBinding(cm.knob[i].tap);
    x["hold"] = shantyman::formatBinding(cm.knob[i].hold);
    x["heldTurn"] = shantyman::heldTurnName(cm.knob[i].heldTurn);
    if (cm.knob[i].offAtMin) x["offAtMin"] = true;
    x["feel"] = cm.knob[i].feel;
  }
  o["drawerPhono"] = cm.drawerOpensPhono;
}

static bool parse(JsonVariantConst v, ControlMap& out) {
  out = shantyman::defaultControls();
  int n = v["keyCount"] | -1;
  if (n < 1 || n > KEY_COUNT) return false;
  out.keyCount = (uint8_t)n;
  JsonArrayConst keys = v["keys"];
  for (int k = 0; k < KEY_COUNT; k++) {
    out.keyTap[k] = out.keyHold[k] = Binding();
    if (k >= (int)keys.size()) continue;
    if (!shantyman::parseBinding((const char*)(keys[k]["tap"] | "none"), out.keyTap[k])) return false;
    if (!shantyman::parseBinding((const char*)(keys[k]["hold"] | "none"), out.keyHold[k])) return false;
  }
  JsonArrayConst knobs = v["knobs"];
  if (knobs.size() != KNOB_COUNT) return false;
  for (int i = 0; i < KNOB_COUNT; i++) {
    auto& kc = out.knob[i];
    if (!shantyman::parseKnobTurn((const char*)(knobs[i]["turn"] | "none"), kc.turn)) return false;
    if (!shantyman::parseBinding((const char*)(knobs[i]["tap"] | "none"), kc.tap)) return false;
    if (!shantyman::parseBinding((const char*)(knobs[i]["hold"] | "none"), kc.hold)) return false;
    if (!shantyman::parseHeldTurn((const char*)(knobs[i]["heldTurn"] | "none"), kc.heldTurn)) return false;
    kc.offAtMin = knobs[i]["offAtMin"] | false;
    kc.feel = (uint8_t)constrain((int)(knobs[i]["feel"] | 2), 0, 3);
  }
  out.drawerOpensPhono = v["drawerPhono"] | true;
  return true;
}

static void save() {
  JsonDocument d;
  toJson(d.to<JsonObject>());
  File f = LittleFS.open("/controls.json", "w");
  if (!f) return;
  serializeJson(d, f);
  f.close();
}

void begin() {
  File f = LittleFS.open("/controls.json", "r");
  if (f) {
    JsonDocument d;
    ControlMap m;
    if (!deserializeJson(d, f) && parse(d.as<JsonVariantConst>(), m)) cm = m;
    else log_w("/controls.json unreadable; using the default layout");
    f.close();
  }
  applyHolds();
}

uint32_t revision() { return rev; }

bool fromJson(JsonVariantConst v) {
  ControlMap m;
  if (!parse(v, m)) return false;
  cm = m;
  rev++;
  applyHolds();
  save();
  touchState(false);
  return true;
}

void reset() {
  cm = shantyman::defaultControls();
  rev++;
  applyHolds();
  LittleFS.remove("/controls.json");
  touchState(false);
}

}  // namespace panel
