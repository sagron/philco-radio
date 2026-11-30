#include "modes.h"

#include <LittleFS.h>
#include <Preferences.h>

#include <vector>

#include "app_state.h"
#include "bands.h"
#include "commands.h"
#include "light_scenes.h"
#include "radio.h"

namespace modes {

struct Mode {
  String name, scene, music = "keep", value, profile;
  int volume = -1, sleep = 0;
};
static std::vector<Mode> list;
static int cur = -1;
static const char* FILE_PATH = "/modes.json";
static const size_t MAX_MODES = 16;

static std::vector<Mode> builtIns() {
  auto m = [](const char* name, const char* scene, const char* genre, const char* profile, int vol, int sleep) {
    Mode x;
    x.name = name;
    x.scene = scene;
    x.music = "genre";
    x.value = genre;
    x.profile = profile;
    x.volume = vol;
    x.sleep = sleep;
    return x;
  };
  Mode classic;  // the radio as it was: Classic lights, Vintage sound, back to the dial
  classic.name = "Classic";
  classic.scene = "Classic";
  classic.music = "radio";
  classic.profile = "Vintage";
  return {
      classic,
      m("Party", "Rainbow", "dance", "Music", 60, 0),
      m("Dinner", "Warm glow", "jazz", "Music", 30, 0),
      m("Bedtime", "Night", "ambient", "", 18, 30),
      m("Sexy time", "Velvet", "rnb", "Music", 28, 60),
  };
}

static void toJson(const Mode& m, JsonObject o) {
  o["name"] = m.name;
  o["scene"] = m.scene;
  o["music"] = m.music;
  o["value"] = m.value;
  o["profile"] = m.profile;
  o["volume"] = m.volume;
  o["sleep"] = m.sleep;
}
static bool fromJson(JsonVariantConst o, Mode& m, String& err) {
  m.name = (const char*)(o["name"] | "");
  m.name.trim();
  if (!m.name.length() || m.name.length() > 30 || m.name.indexOf('"') >= 0) return err = "Names are 1–30 characters, no quotes.", false;
  m.scene = (const char*)(o["scene"] | "");
  m.music = (const char*)(o["music"] | "keep");
  m.value = (const char*)(o["value"] | "");
  m.value.trim();
  m.profile = (const char*)(o["profile"] | "");
  m.volume = o["volume"] | -1;
  m.sleep = o["sleep"] | 0;
  if (m.music != "keep" && m.music != "genre" && m.music != "internet" && m.music != "station" && m.music != "radio")
    return err = "Unknown kind of music.", false;
  if (m.music != "keep" && m.music != "radio" && !m.value.length()) return err = "Say what to play (a genre, a station…).", false;
  if (m.value.length() > 60 || m.scene.length() > 30 || m.profile.length() > 30) return err = "That's too long.", false;
  if (m.volume < -1 || m.volume > 100) m.volume = -1;
  if (m.sleep < 0 || m.sleep > 180) m.sleep = 0;
  return true;
}

static void persist() {
  JsonDocument d;
  exportJson(d.to<JsonArray>());
  File f = LittleFS.open(FILE_PATH, "w");
  if (f) {
    serializeJson(d, f);
    f.close();
  }
}

void begin() {
  File f = LittleFS.open(FILE_PATH, "r");
  JsonDocument d;
  list.clear();
  if (f && !deserializeJson(d, f) && d.is<JsonArray>()) {
    String err;
    for (JsonVariantConst o : d.as<JsonArrayConst>()) {
      Mode m;
      if (fromJson(o, m, err) && list.size() < MAX_MODES) list.push_back(m);
    }
  } else {
    list = builtIns();
  }
  if (f) f.close();
}

int count() { return list.size(); }
String name(int i) { return i >= 0 && i < (int)list.size() ? list[i].name : String(); }
int current() { return cur; }
void changed() { cur = -1; }

bool apply(int i, bool guest) {
  if (i < 0 || i >= (int)list.size()) return false;
  const Mode m = list[i];  // a copy: applying can't be confused by an edit in between
  if (!state.power) cmd::setPower(true);
  if (m.scene.length()) {
    scenes::ensureBuiltIn(m.scene.c_str());
    scenes::applyByName(m.scene.c_str());
  }
  if (m.profile.length())
    for (size_t p = 0; p < profiles.size(); p++)
      if (profiles[p].name.equalsIgnoreCase(m.profile)) {
        cmd::selectProfile((int)p);
        break;
      }
  if (m.volume >= 0) cmd::setVolume(guest ? min(m.volume, (int)state.guestMaxVol) : m.volume);
  if (m.sleep > 0) cmd::setSleep(m.sleep);
  if (m.music == "genre") {
    String label = m.value;
    if (label.length()) label.setCharAt(0, toupper(label[0]));
    radio::playGenre(m.value, label);
  } else if (m.music == "internet") {
    const auto& tab = radio::table();
    for (size_t k = 0; k < tab.internet.size(); k++)
      if (m.value.equalsIgnoreCase(tab.internet[k].name.c_str())) {
        radio::playInternet((int)k);
        break;
      }
  } else if (m.music == "radio") {  // the dial: a band ("FM"), or the one used last
    shantyman::Band b = state.band;
    if (m.value.length()) shantyman::bandFromName(m.value.c_str(), b);
    radio::selectBand(b);
  } else if (m.music == "station") {  // "FM:97300"
    int c = m.value.indexOf(':');
    shantyman::Band b;
    if (c > 0 && shantyman::bandFromName(m.value.substring(0, c).c_str(), b)) {
      radio::selectBand(b);
      radio::tuneTo((uint32_t)m.value.substring(c + 1).toInt());
    }
  }
  cur = i;
  touchState();
  return true;
}

bool applyByName(const char* n, bool guest) {
  for (int i = 0; i < (int)list.size(); i++)
    if (list[i].name.equalsIgnoreCase(n)) return apply(i, guest);
  return false;
}

bool save(JsonVariantConst o, String& err) {
  Mode m;
  if (!fromJson(o, m, err)) return false;
  for (auto& x : list)
    if (x.name.equalsIgnoreCase(m.name)) {
      x = m;
      persist();
      touchState();
      return true;
    }
  if (list.size() >= MAX_MODES) return err = "That's the most modes the radio keeps (16).", false;
  list.push_back(m);
  persist();
  touchState();
  return true;
}

bool remove(int i) {
  if (i < 0 || i >= (int)list.size()) return false;
  list.erase(list.begin() + i);
  if (cur == i) cur = -1;
  else if (cur > i) cur--;
  persist();
  touchState();
  return true;
}

void reset() {
  list = builtIns();
  cur = -1;
  persist();
  touchState();
}

void addStatus(JsonObject o) {
  JsonArray a = o["list"].to<JsonArray>();
  for (auto& m : list) toJson(m, a.add<JsonObject>());
  o["current"] = cur;
}

void exportJson(JsonArray out) {
  for (auto& m : list) toJson(m, out.add<JsonObject>());
}

void restore(JsonArrayConst in) {
  std::vector<Mode> next;
  String err;
  for (JsonVariantConst o : in) {
    Mode m;
    if (fromJson(o, m, err) && next.size() < MAX_MODES) next.push_back(m);
  }
  list = next;
  cur = -1;
  persist();
}

}  // namespace modes
