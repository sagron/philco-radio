#include "controls.h"

#include <stdlib.h>

namespace shantyman {

static const char* const ACTION_NAMES[] = {
    "none",     "power",        "restart",     "am",          "sw",   "fm",    "amfm",
    "bands",    "phono",        "bluetooth",   "usb",         "network", "internet", "radioPhono", "storeStation", "music", "favorite",
    "nextFavorite", "nextStation", "prevStation", "mute",     "pair", "sleep", "resetTreble",
    "resetBass", "station", "playPause", "volUp", "volDown", "mood", "nextMood", "prevMood", "lights"};
static_assert(sizeof ACTION_NAMES / sizeof ACTION_NAMES[0] == (size_t)Action::COUNT, "action names");

static const char* const TURN_NAMES[] = {"none", "volume", "treble", "bass", "tune", "band", "brightness", "mood"};
static_assert(sizeof TURN_NAMES / sizeof TURN_NAMES[0] == (size_t)KnobTurn::COUNT, "turn names");
static const char* const HELD_NAMES[] = {"none", "profile"};

ControlMap defaultControls() {
  ControlMap m;
  m.keyCount = 6;
  m.keyTap[0].action = Action::Power;
  m.keyHold[0].action = Action::Restart;
  m.keyTap[1].action = Action::BandAM;
  m.keyHold[1].action = Action::Favorite;
  m.keyTap[2].action = Action::BandSW;
  m.keyHold[2].action = Action::Favorite;
  m.keyTap[3].action = Action::BandFM;
  m.keyHold[3].action = Action::Favorite;
  m.keyTap[4].action = Action::Phono;
  m.keyHold[4].action = Action::Music;
  m.keyTap[5].action = Action::Bluetooth;
  m.keyHold[5].action = Action::Pair;
  m.knob[0].turn = KnobTurn::Volume;  // upper left
  m.knob[0].tap.action = Action::Mute;
  m.knob[0].hold.action = Action::Pair;
  m.knob[1].turn = KnobTurn::Treble;  // lower left
  m.knob[1].tap.action = Action::ResetTreble;
  m.knob[1].heldTurn = HeldTurn::Profile;
  m.knob[2].turn = KnobTurn::Bass;  // upper right
  m.knob[2].tap.action = Action::ResetBass;
  m.knob[3].turn = KnobTurn::Tune;  // lower right
  m.knob[3].tap.action = Action::NextStation;
  return m;
}

bool parseBinding(const std::string& s, Binding& out) {
  out = Binding();
  std::string name = s.substr(0, s.find(':'));
  for (int i = 0; i < (int)Action::COUNT; i++) {
    if (name != ACTION_NAMES[i]) continue;
    out.action = (Action)i;
    if (out.action == Action::Mood) {  // mood:<id>, ids are short letters, digits and dashes
      std::string id = s.size() > name.size() + 1 ? s.substr(name.size() + 1) : "";
      bool ok = !id.empty() && id.size() <= 32;
      for (char c : id) ok &= (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
      if (!ok) break;
      out.mood = id;
      return true;
    }
    if (out.action != Action::Station) return name == s;
    // station:<band>:<khz>
    size_t a = s.find(':'), b = s.find(':', a + 1);
    if (a == std::string::npos || b == std::string::npos) break;
    Band band;
    if (!bandFromName(s.substr(a + 1, b - a - 1).c_str(), band)) break;
    char* end = nullptr;
    long khz = strtol(s.c_str() + b + 1, &end, 10);
    if (*end || khz < (long)bandInfo(band).minKhz || khz > (long)bandInfo(band).maxKhz) break;
    out.band = band;
    out.khz = (uint32_t)khz;
    return true;
  }
  out = Binding();
  return false;
}

std::string formatBinding(const Binding& b) {
  if ((int)b.action >= (int)Action::COUNT) return "none";
  std::string s = ACTION_NAMES[(int)b.action];
  if (b.action == Action::Station) s += std::string(":") + bandInfo(b.band).name + ":" + std::to_string(b.khz);
  if (b.action == Action::Mood) s += ":" + b.mood;
  return s;
}

static const Override* findOverride(const ControlMap& m, char target, int idx, const std::string& mood) {
  if (mood.empty()) return nullptr;
  for (int i = 0; i < m.overrideCount && i < MAX_OVERRIDES; i++) {
    const Override& o = m.overrides[i];
    if (o.target == target && o.idx == idx && o.mood == mood) return &o;
  }
  return nullptr;
}
static const Binding NONE_BINDING;
const Binding& tapFor(const ControlMap& m, char target, int idx, const std::string& mood) {
  const Override* o = findOverride(m, target, idx, mood);
  if (o && o->hasTap) return o->tap;
  if (target == 'k' && idx >= 0 && idx < MAX_KEYS) return m.keyTap[idx];
  if (target == 'n' && idx >= 0 && idx < KNOBS) return m.knob[idx].tap;
  if (target == 't' && idx >= 0 && idx < MAX_TOUCH) return m.touchTap[idx];
  if (target == 'r' && idx >= 0 && idx < MAX_IR) return m.irTap[idx];
  return NONE_BINDING;
}
const Binding& holdFor(const ControlMap& m, char target, int idx, const std::string& mood) {
  const Override* o = findOverride(m, target, idx, mood);
  if (o && o->hasHold) return o->hold;
  if (target == 'k' && idx >= 0 && idx < MAX_KEYS) return m.keyHold[idx];
  if (target == 'n' && idx >= 0 && idx < KNOBS) return m.knob[idx].hold;
  if (target == 't' && idx >= 0 && idx < MAX_TOUCH) return m.touchHold[idx];
  if (target == 'r' && idx >= 0 && idx < MAX_IR) return m.irHold[idx];
  return NONE_BINDING;
}
int irButton(const ControlMap& m, const std::string& code) {
  if (code.empty()) return -1;
  for (int i = 0; i < m.irCount && i < MAX_IR; i++) if (m.irCode[i] == code) return i;
  return -1;
}
bool actionSteps(Action a) {
  return a == Action::VolumeUp || a == Action::VolumeDown || a == Action::NextStation || a == Action::PrevStation;
}
KnobTurn turnFor(const ControlMap& m, int knob, const std::string& mood) {
  const Override* o = findOverride(m, 'n', knob, mood);
  if (o && o->hasTurn) return o->turn;
  return knob >= 0 && knob < KNOBS ? m.knob[knob].turn : KnobTurn::None;
}

int PotFilter::update(int raw, int rawMax) {
  if (rawMax <= 0) return -1;
  float v = raw * 1000.0f / rawMax;
  v = v < 0 ? 0 : v > 1000 ? 1000 : v;
  avg = avg < 0 ? v : avg + (v - avg) * 0.25f;  // smooth out the pot's noise
  int lvl = (int)(avg + 0.5f);
  // Snap to the ends, so all the way down really is 0 and all the way up 1000.
  if (lvl < 8) lvl = 0;
  if (lvl > 992) lvl = 1000;
  // Report only a real move (1.2% of the travel), or reaching an end.
  if (last < 0 || abs(lvl - last) >= 12 || ((lvl == 0 || lvl == 1000) && lvl != last)) {
    last = lvl;
    return lvl;
  }
  return -1;
}

static const char* const WIRE_NAMES[] = {"expander", "gpio", "none"};
static const char* const KNOBTYPE_NAMES[] = {"auto", "encoder", "pot", "none"};
bool parseWireSrc(const std::string& s, WireSrc& out) {
  for (int i = 0; i < 3; i++) if (s == WIRE_NAMES[i]) { out = (WireSrc)i; return true; }
  return false;
}
const char* wireSrcName(WireSrc w) { return (int)w < 3 ? WIRE_NAMES[(int)w] : "none"; }
bool parseKnobType(const std::string& s, KnobType& out) {
  for (int i = 0; i < 4; i++) if (s == KNOBTYPE_NAMES[i]) { out = (KnobType)i; return true; }
  return false;
}
const char* knobTypeName(KnobType t) { return (int)t < 4 ? KNOBTYPE_NAMES[(int)t] : "none"; }

bool parseKnobTurn(const std::string& s, KnobTurn& out) {
  for (int i = 0; i < (int)KnobTurn::COUNT; i++)
    if (s == TURN_NAMES[i]) {
      out = (KnobTurn)i;
      return true;
    }
  return false;
}
const char* knobTurnName(KnobTurn t) { return (int)t < (int)KnobTurn::COUNT ? TURN_NAMES[(int)t] : "none"; }

bool parseHeldTurn(const std::string& s, HeldTurn& out) {
  for (int i = 0; i < (int)HeldTurn::COUNT; i++)
    if (s == HELD_NAMES[i]) {
      out = (HeldTurn)i;
      return true;
    }
  return false;
}
const char* heldTurnName(HeldTurn t) { return (int)t < (int)HeldTurn::COUNT ? HELD_NAMES[(int)t] : "none"; }

MinTurn minTurn(int value, int minimum, int dir, int& clicksPast, int clicksNeeded) {
  if (dir > 0 || value > minimum) {
    clicksPast = 0;
    return MinTurn::Adjust;
  }
  if (++clicksPast >= clicksNeeded) {
    clicksPast = 0;
    return MinTurn::Off;
  }
  return MinTurn::Wait;
}

uint32_t holdMsFor(Action a) {
  if (a == Action::Restart) return 10000;
  if (a == Action::Pair) return 3000;
  return 1500;
}

bool actionWakes(Action a) {
  switch (a) {
    case Action::Power:
    case Action::BandAM:
    case Action::BandSW:
    case Action::BandFM:
    case Action::FlipAMFM:
    case Action::CycleBands:
    case Action::Phono:
    case Action::Bluetooth:
    case Action::Usb:
    case Action::Network:
    case Action::Internet:
    case Action::RadioPhono:
    case Action::Music:
    case Action::Station:
    case Action::Pair:
    case Action::Restart:
    case Action::Mood:
    case Action::NextMood:
    case Action::PrevMood:
      return true;
    default:
      return false;
  }
}

}  // namespace shantyman
