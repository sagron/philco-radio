#include "panel.h"

#include "outage.h"

#include "ir_decode.h"

#include <LittleFS.h>

#include <memory>

#include "announce.h"
#include "app_state.h"
#include "commands.h"
#include "knobs.h"
#include "moods.h"
#include "radio.h"
#include "settings.h"

using shantyman::Action;
using shantyman::Band;
using shantyman::Binding;
using shantyman::ButtonEvent;
using shantyman::ControlMap;
using shantyman::HeldTurn;
using shantyman::KnobTurn;

namespace panel {

// A control map is over 6 KB: always on the heap, never on a task's stack (the main task has 12 KB
// for everything it does, the web server's 10 KB serves requests too). Null if there's no memory.
static std::unique_ptr<ControlMap> defaultMap() {
  return std::unique_ptr<ControlMap>(new (std::nothrow) ControlMap(shantyman::defaultControls()));
}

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
    case Action::Restart:
      if (announce::event("restart", false)) announce::afterClips([] { ESP.restart(); });
      else ESP.restart();
      break;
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
      // No turntable connected: the key is just Radio.
      if (!state.hasPhono || (wasOn && state.source == Source::Phono)) radio::selectBand(state.band);
      else cmd::selectSource(Source::Phono);
      break;
    case Action::StoreStation: storeStation(key); break;
    case Action::Internet: wake(); radio::playInternet(state.internetIdx); break;
    case Action::Music:
      // The USB drive; with none found, the media library if there's a server. Otherwise USB anyway:
      // that makes the radio look for a drive again and play it if one is there now.
      wake();
      if (state.usbDrive == 1 && state.mediaServers > 0) cmd::selectSource(Source::Network);
      else cmd::selectSource(Source::Usb);
      break;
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
      announce::sleepSet(next);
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
    case Action::PlayPause: cmd::playPause(); break;
    case Action::VolumeUp: cmd::setVolume(state.volume + state.volStep); break;
    case Action::VolumeDown: cmd::setVolume(state.volume - state.volStep); break;
    case Action::Mood: moods::applyId(b.mood.c_str(), moods::Mine{}); break;
    case Action::NextMood:
    case Action::PrevMood: {
      String id = moods::stepId(b.action == Action::NextMood ? 1 : -1);
      if (id.length()) moods::applyId(id.c_str(), moods::Mine{});
      break;
    }
    case Action::Lights: {  // the radio's own lights off, and back on at their last brightness
      static uint8_t was = 180;
      if (state.brightness) { was = state.brightness; state.brightness = 0; }
      else state.brightness = was ? was : 180;
      announce::event(state.brightness ? "lights-on" : "lights-off");
      touchState(false);
      break;
    }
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
    case KnobTurn::Brightness:
      state.brightness = constrain((int)state.brightness + d * 8, 0, 255);
      touchState(false);
      break;
    case KnobTurn::Mood: {  // one mood per click, however fast it's turned
      static uint32_t lastAt = 0;
      if (millis() - lastAt < 300) break;
      lastAt = millis();
      String id = moods::stepId(d > 0 ? 1 : -1);
      if (id.length()) moods::applyId(id.c_str(), moods::Mine{});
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

// A slider or potentiometer sets a level directly (lvl 0..1000).
static void setLevel(KnobTurn t, int lvl) {
  switch (t) {
    case KnobTurn::Volume:
      if (lvl == 0 && state.power) { cmd::setVolume(0); break; }
      if (!state.power && lvl > 20) cmd::setPower(true);
      cmd::setVolume(lvl * 100 / 1000);
      break;
    case KnobTurn::Treble: if (state.power) cmd::setTreble(-10 + lvl * 20 / 1000); break;
    case KnobTurn::Bass: if (state.power) cmd::setBass(-10 + lvl * 20 / 1000); break;
    case KnobTurn::Brightness: state.brightness = lvl * 255 / 1000; touchState(false); break;
    case KnobTurn::Band: {
      if (!state.power) break;
      int b = lvl < 333 ? 0 : lvl < 667 ? 1 : 2;
      if (state.source != Source::Radio || static_cast<int>(state.band) != b) radio::selectBand(static_cast<Band>(b));
      break;
    }
    case KnobTurn::Tune: {  // across the band, like a dial
      if (!state.power || state.source != Source::Radio) break;
      const auto& bi = shantyman::bandInfo(state.band);
      radio::tuneTo(bi.minKhz + (uint32_t)((uint64_t)(bi.maxKhz - bi.minKhz) * lvl / 1000));
      break;
    }
    default: break;
  }
}

static uint32_t restartAt = 0;

void handle(const InputEvents& ev) {
  if (restartAt && (int32_t)(millis() - restartAt) > 0) ESP.restart();  // new wiring takes effect
  // A power cut: whatever its job, any key silences an alert that's sounding, else turns the
  // emergency light on or off (the knobs are dark; nothing else they do works on the battery).
  if (outage::active()) {
    for (int i = 0; i < BTN_COUNT; i++)
      if (ev.btn[i] == ButtonEvent::Tap) {
        outage::keyTap();
        break;
      }
    return;
  }
  std::string mood = moods::currentId().c_str();
  for (int k = 0; k < cm.keyCount && k < KEY_COUNT; k++) {
    ButtonEvent e = ev.btn[keyBtn(k)];
    if (e == ButtonEvent::Tap) run(shantyman::tapFor(cm, 'k', k, mood), k);
    else if (e == ButtonEvent::Hold) run(shantyman::holdFor(cm, 'k', k, mood), k);
  }
  for (int i = 0; i < KNOB_COUNT; i++) {
    const auto& kc = cm.knob[i];
    KnobTurn kt = shantyman::turnFor(cm, i, mood);
    if (ev.pot[i] >= 0) setLevel(kt, ev.pot[i]);
    if (int d = ev.knob[i]) {
      if (kc.heldTurn == HeldTurn::Profile && inputs::isDown(pushBtn(i))) {
        turnedWhileHeld[i] = true;
        int n = (int)profiles.size();
        if (state.power && n) cmd::selectProfile(((int)state.profile + (d > 0 ? 1 : -1) + n) % n);
      } else {
        if (!(kc.offAtMin && offAtMinTurn(i, kt, d))) turn(i, kt, d);
      }
    }
    ButtonEvent e = ev.btn[pushBtn(i)];
    if (e == ButtonEvent::Tap) {
      if (turnedWhileHeld[i]) turnedWhileHeld[i] = false;  // that push was for choosing a profile
      else run(shantyman::tapFor(cm, 'n', i, mood));
    } else if (e == ButtonEvent::Hold) {
      run(shantyman::holdFor(cm, 'n', i, mood));
    }
  }
  if (ev.drawerOpened && cm.drawerOpensPhono) cmd::selectSource(Source::Phono);
}

// A touchscreen button on the display (i), tapped or held.
void touch(int i, bool hold) {
  if (i < 0 || i >= cm.touchCount || i >= shantyman::MAX_TOUCH) return;
  std::string mood = moods::currentId().c_str();
  run(hold ? shantyman::holdFor(cm, 't', i, mood) : shantyman::tapFor(cm, 't', i, mood));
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
    const auto& w = cm.knobWire[i];
    x["type"] = shantyman::knobTypeName(w.type);
    if (w.a >= 0) x["a"] = w.a;
    if (w.b >= 0) x["b"] = w.b;
    x["push"] = shantyman::wireSrcName(w.push);
    if (w.pushPin >= 0) x["pushPin"] = w.pushPin;
    if (w.reversed) x["reversed"] = true;
    if (!cm.knobName[i].empty()) x["name"] = cm.knobName[i];
  }
  for (int k = 0; k < KEY_COUNT; k++) {
    JsonObject x = keys[k];
    x["src"] = shantyman::wireSrcName(cm.keyWire[k].src);
    if (cm.keyWire[k].pin >= 0) x["pin"] = cm.keyWire[k].pin;
    if (!cm.keyName[k].empty()) x["name"] = cm.keyName[k];
  }
  o["drawerPhono"] = cm.drawerOpensPhono;
  JsonArray touch = o["touch"].to<JsonArray>();
  for (int t = 0; t < cm.touchCount && t < shantyman::MAX_TOUCH; t++) {
    JsonObject x = touch.add<JsonObject>();
    x["name"] = cm.touchName[t];
    x["tap"] = shantyman::formatBinding(cm.touchTap[t]);
    x["hold"] = shantyman::formatBinding(cm.touchHold[t]);
  }
  if (cm.irPin >= 0) o["irPin"] = cm.irPin;
  JsonArray ir = o["ir"].to<JsonArray>();
  for (int i = 0; i < cm.irCount && i < shantyman::MAX_IR; i++) {
    JsonObject x = ir.add<JsonObject>();
    x["code"] = cm.irCode[i];
    if (!cm.irName[i].empty()) x["name"] = cm.irName[i];
    x["tap"] = shantyman::formatBinding(cm.irTap[i]);
    if (cm.irHold[i].action != shantyman::Action::None) x["hold"] = shantyman::formatBinding(cm.irHold[i]);
  }
  JsonArray ov = o["overrides"].to<JsonArray>();
  for (int v = 0; v < cm.overrideCount && v < shantyman::MAX_OVERRIDES; v++) {
    const auto& r = cm.overrides[v];
    JsonObject x = ov.add<JsonObject>();
    x["mood"] = r.mood;
    x["target"] = String(r.target);
    x["idx"] = r.idx;
    if (r.hasTap) x["tap"] = shantyman::formatBinding(r.tap);
    if (r.hasHold) x["hold"] = shantyman::formatBinding(r.hold);
    if (r.hasTurn) x["turn"] = shantyman::knobTurnName(r.turn);
  }
}

// Text from the app, kept short and printable.
static std::string cleanName(const char* s, size_t max = 24) {
  std::string out;
  for (const char* p = s ? s : ""; *p && out.size() < max; p++) if ((unsigned char)*p >= 0x20 && *p != '"' && *p != '<') out += *p;
  return out;
}

static bool parse(JsonVariantConst v, ControlMap& out) {
  auto d = defaultMap();
  if (!d) return false;
  out = std::move(*d);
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
    auto& w = out.knobWire[i];
    if (!shantyman::parseKnobType((const char*)(knobs[i]["type"] | "auto"), w.type)) return false;
    w.a = (int8_t)constrain((int)(knobs[i]["a"] | -1), -1, 54);
    w.b = (int8_t)constrain((int)(knobs[i]["b"] | -1), -1, 54);
    if (!shantyman::parseWireSrc((const char*)(knobs[i]["push"] | "expander"), w.push)) return false;
    w.pushPin = (int8_t)constrain((int)(knobs[i]["pushPin"] | -1), -1, 54);
    w.reversed = knobs[i]["reversed"] | false;
    out.knobName[i] = cleanName(knobs[i]["name"] | "");
  }
  for (int k = 0; k < KEY_COUNT && k < (int)keys.size(); k++) {
    if (!shantyman::parseWireSrc((const char*)(keys[k]["src"] | "expander"), out.keyWire[k].src)) return false;
    out.keyWire[k].pin = (int8_t)constrain((int)(keys[k]["pin"] | -1), -1, 54);
    out.keyName[k] = cleanName(keys[k]["name"] | "");
  }
  out.drawerOpensPhono = v["drawerPhono"] | true;
  JsonArrayConst touch = v["touch"];
  out.touchCount = 0;
  for (JsonVariantConst x : touch) {
    if (out.touchCount >= shantyman::MAX_TOUCH) break;
    int t = out.touchCount;
    out.touchName[t] = cleanName(x["name"] | "", 16);
    if (!shantyman::parseBinding((const char*)(x["tap"] | "none"), out.touchTap[t])) return false;
    if (!shantyman::parseBinding((const char*)(x["hold"] | "none"), out.touchHold[t])) return false;
    out.touchCount++;
  }
  out.irPin = (int8_t)constrain((int)(v["irPin"] | -1), -1, 54);
  if (out.irPin >= 0) {  // the receiver's pin can't also be a button or a knob
    for (int k = 0; k < KEY_COUNT; k++) if (out.keyWire[k].src == shantyman::WireSrc::Gpio && out.keyWire[k].pin == out.irPin) return false;
    for (int i = 0; i < KNOB_COUNT; i++) {
      const auto& w = out.knobWire[i];
      if (w.a == out.irPin || w.b == out.irPin || (w.push == shantyman::WireSrc::Gpio && w.pushPin == out.irPin)) return false;
    }
  }
  out.irCount = 0;
  for (JsonVariantConst x : v["ir"].as<JsonArrayConst>()) {
    if (out.irCount >= shantyman::MAX_IR) break;
    int i = out.irCount;
    out.irCode[i] = (const char*)(x["code"] | "");
    if (!shantyman::irCodeValid(out.irCode[i])) return false;
    out.irName[i] = cleanName(x["name"] | "", 16);
    if (!shantyman::parseBinding((const char*)(x["tap"] | "none"), out.irTap[i])) return false;
    if (!shantyman::parseBinding((const char*)(x["hold"] | "none"), out.irHold[i])) return false;
    out.irCount++;
  }
  out.overrideCount = 0;
  for (JsonVariantConst x : v["overrides"].as<JsonArrayConst>()) {
    if (out.overrideCount >= shantyman::MAX_OVERRIDES) break;
    auto& r = out.overrides[out.overrideCount];
    r = shantyman::Override();
    r.mood = cleanName(x["mood"] | "", 32);
    const char* tg = x["target"] | "k";
    r.target = tg[0];
    r.idx = (uint8_t)constrain((int)(x["idx"] | 0), 0, 31);
    if (r.mood.empty() || (r.target != 'k' && r.target != 'n' && r.target != 't' && r.target != 'r')) return false;
    if (x["tap"].is<const char*>()) { if (!shantyman::parseBinding(x["tap"].as<const char*>(), r.tap)) return false; r.hasTap = true; }
    if (x["hold"].is<const char*>()) { if (!shantyman::parseBinding(x["hold"].as<const char*>(), r.hold)) return false; r.hasHold = true; }
    if (x["turn"].is<const char*>()) { if (!shantyman::parseKnobTurn(x["turn"].as<const char*>(), r.turn)) return false; r.hasTurn = true; }
    out.overrideCount++;
  }
  return true;
}

static bool sameWiring(const ControlMap& a, const ControlMap& b) {
  if (a.irPin != b.irPin) return false;
  for (int k = 0; k < KEY_COUNT; k++)
    if (a.keyWire[k].src != b.keyWire[k].src || a.keyWire[k].pin != b.keyWire[k].pin) return false;
  for (int i = 0; i < KNOB_COUNT; i++) {
    const auto &x = a.knobWire[i], &y = b.knobWire[i];
    if (x.type != y.type || x.a != y.a || x.b != y.b || x.push != y.push || x.pushPin != y.pushPin || x.reversed != y.reversed) return false;
  }
  return true;
}

static void save() {
  JsonDocument d;
  toJson(d.to<JsonObject>());
  settings::saveJson("/controls.json", d);
}

void begin() {
  JsonDocument d;
  DeserializationError e = settings::loadJson("/controls.json", d);
  if (e != DeserializationError::EmptyInput) {  // there's a file
    auto m = defaultMap();
    if (!e && m && parse(d.as<JsonVariantConst>(), *m)) cm = std::move(*m);
    else log_w("/controls.json unreadable; using the default layout");
  }
  applyHolds();
}

uint32_t revision() { return rev; }

bool fromJson(JsonVariantConst v) {
  auto m = defaultMap();
  if (!m || !parse(v, *m)) return false;
  if (!sameWiring(cm, *m)) restartAt = millis() + 1500;  // pins are set up at start-up
  cm = std::move(*m);
  rev++;
  applyHolds();
  save();
  touchState(false);
  return true;
}

void reset() {
  auto d = defaultMap();
  if (!d) {
    log_e("panel: out of memory: the controls weren't reset");
    return;
  }
  cm = std::move(*d);
  rev++;
  applyHolds();
  LittleFS.remove("/controls.json");
  touchState(false);
}

}  // namespace panel
