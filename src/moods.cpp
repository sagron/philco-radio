#include "moods.h"
#include "overrides.h"
#include "holidays.h"
#include <Preferences.h>

#include <LittleFS.h>
#include <esp_random.h>

#include "app_state.h"
#include "ha_links.h"
#include "bands.h"
#include "commands.h"
#include "hub_logic.h"
#include "light_scenes.h"
#include "radio.h"

namespace moods {

// Read by the web server's task (each screen's own scenes and moods), changed by the main loop.
static SemaphoreHandle_t mu = nullptr;
struct Guard {
  Guard() {
    if (!mu) mu = xSemaphoreCreateRecursiveMutex();
    xSemaphoreTakeRecursive(mu, portMAX_DELAY);
  }
  ~Guard() { xSemaphoreGiveRecursive(mu); }
};

struct Mood {
  String id, name, owner;  // owner "" = the radio's
  bool shared = true;
  String scene, music = "keep", value, profile;  // scene: a scene id
  int volume = -1, sleep = 0;
  String vis;  // the display's visualizer while it plays ("" = leave it): fireworks, xmas-tree…
  // Devices in Home Assistant it switches (ha_links.h): on or off when it starts, and (linksOff)
  // the ones it turned on back off when it ends. Only admins set these.
  std::vector<halinks::Link> links;
  bool linksOff = true;
};
static std::vector<Mood> list;
static int cur = -1;
// The lights as they were before the mood on now started, to go back to when it ends.
static LightLook beforeLook;
static String beforeScene;
static const char* FILE_PATH = "/moods.json";
static const size_t MAX_MOODS = 32;

static bool isMine(const String& owner, const Mine& mine) {
  for (auto& p : mine)
    if (owner == p.c_str()) return true;
  return false;
}
static bool visible(const Mood& m, const Mine& mine) { return m.owner.isEmpty() || m.shared || isMine(m.owner, mine); }
static bool mayEdit(const Mood& m, const Mine& mine, bool admin) { return admin || m.owner.isEmpty() || isMine(m.owner, mine); }
static int findId(const char* id) {
  for (int i = 0; i < (int)list.size(); i++)
    if (list[i].id == id) return i;
  return -1;
}
static String key(const String& n) {
  String k;
  for (char c : n)
    if (c != ' ') k += (char)tolower(c);
  return k;
}
// Names are unique within what anyone sees (as for scenes): something everyone sees can't match
// any name; a profile's own only names everyone sees and that profile's own.
static bool nameFree(const String& name, const String& owner, bool shared, const String& except) {
  bool everyone = owner.isEmpty() || shared;
  String k = key(name);
  for (auto& x : list) {
    if (x.id == except || key(x.name) != k) continue;
    if (everyone || x.owner.isEmpty() || x.shared || x.owner == owner) return false;
  }
  return true;
}
static String newId() {
  char b[10];
  snprintf(b, sizeof b, "m%08lx", (unsigned long)esp_random());
  return b;
}
static bool validId(const String& id) {
  if (!id.length() || id.length() > 20) return false;
  for (char c : id)
    if (!isalnum((unsigned char)c) && c != '-') return false;
  return true;
}

static std::vector<Mood> builtInsRaw() {
  auto m = [](const char* id, const char* name, const char* scene, const char* music, const char* value, const char* profile, int vol,
              int sleep) {
    Mood x;
    x.id = id;
    x.name = name;
    x.scene = scene;
    x.music = music;
    x.value = value;
    x.profile = profile;
    x.volume = vol;
    x.sleep = sleep;
    return x;
  };
  return {
      m("classic", "Classic", "classic", "radio", "", "Vintage", -1, 0),  // the radio as it was
      m("party", "Party", "rainbow", "genre", "dance", "Music", 60, 0),
      m("dinner", "Dinner", "warm-glow", "genre", "jazz", "Music", 30, 0),
      m("bedtime", "Bedtime", "night", "genre", "ambient", "", 18, 30),
      // Nightlight: dim warm lights and no sound (the radio turns off and shows this as its off look).
      m("nightlight", "Nightlight", "nightlight", "off", "", "", -1, 0),
      m("romantic", "Romantic", "velvet", "genre", "rnb", "Music", 28, 60),
      // Movie: the TV input (where one is wired), lights down to Cinema, the Voice profile for clear dialogue.
      m("movie", "Movie", "cinema", "tv", "", "Voice", 40, 0),
      // Holidays: offered up front in their season (holidays.cpp). Music is a Radio Browser tag.
      m("christmas", "Christmas", "christmas", "genre", "christmas", "Music", 35, 0),
      m("hanukkah", "Hanukkah", "hanukkah", "genre", "jewish", "Music", 32, 0),
      m("new-years-eve", "New Year's Eve", "new-year", "genre", "party", "Music", 60, 0),
      m("valentines-day", "Valentine's Day", "valentine", "genre", "love songs", "Music", 28, 0),
      m("st-patricks-day", "St. Patrick's Day", "shamrock", "genre", "irish", "Music", 45, 0),
      m("fourth-of-july", "Fourth of July", "fireworks", "genre", "americana", "Music", 50, 0),
      m("halloween", "Halloween", "halloween", "genre", "halloween", "Music", 40, 0),
      m("thanksgiving", "Thanksgiving", "harvest", "genre", "acoustic", "Music", 30, 0),
  };
}
// Each built-in mood's visualizer on the now-playing display (vis-plugins.js).
static const char* builtInVis(const String& id) {
  static const char* const map[][2] = {{"classic", "vu"}, {"party", "tunnel"}, {"dinner", "fireplace"}, {"romantic", "lava"},
                                       {"christmas", "xmas-tree"}, {"hanukkah", "menorah"}, {"new-years-eve", "fireworks"},
                                       {"valentines-day", "hearts"}, {"st-patricks-day", "shamrocks"}, {"fourth-of-july", "fireworks-usa"},
                                       {"halloween", "pumpkins"}, {"thanksgiving", "leaves"}};
  for (auto& r : map)
    if (id == r[0]) return r[1];
  return "";  // Bedtime: no visualizer
}
static std::vector<Mood> builtIns() {
  std::vector<Mood> l = builtInsRaw();
  for (auto& m : l) m.vis = builtInVis(m.id);
  return l;
}

static bool builtInId(const String& id) {
  for (const char* b : {"classic", "party", "dinner", "bedtime", "nightlight", "romantic", "movie", "christmas", "hanukkah", "new-years-eve", "valentines-day",
                        "st-patricks-day", "fourth-of-july", "halloween", "thanksgiving"})
    if (id == b) return true;
  return false;
}
static void toJson(const Mood& m, JsonObject o, bool withOwner) {
  o["id"] = m.id;
  o["name"] = m.name;
  if (m.owner.isEmpty() && builtInId(m.id)) o["builtIn"] = true;
  shantyman::HolidaySeason h;
  if (m.owner.isEmpty() && shantyman::holidaySeason(m.id.c_str(), h)) o["season"] = String(h.from) + "-" + String(h.to);
  if (withOwner && !m.owner.isEmpty()) {
    o["owner"] = m.owner;
    o["shared"] = m.shared;
  }
  o["scene"] = m.scene;
  o["music"] = m.music;
  o["value"] = m.value;
  o["profile"] = m.profile;
  o["volume"] = m.volume;
  o["sleep"] = m.sleep;
  if (m.vis.length()) o["vis"] = m.vis;
  if (!m.links.empty()) {
    JsonArray l = o["links"].to<JsonArray>();
    for (auto& k : m.links) {
      JsonObject x = l.add<JsonObject>();
      x["id"] = k.id;
      x["on"] = k.on;
    }
    o["linksOff"] = m.linksOff;
  }
}
// The settings part (not id, owner or sharing).
static bool fromJson(JsonVariantConst o, Mood& m, String& err) {
  m.name = (const char*)(o["name"] | "");
  m.name.trim();
  if (!m.name.length() || m.name.length() > 30 || m.name.indexOf('"') >= 0) return err = "Names are 1–30 characters, no quotes.", false;
  m.scene = (const char*)(o["scene"] | "");
  if (m.scene.length() && !validId(m.scene)) m.scene = "";
  m.music = (const char*)(o["music"] | "keep");
  m.value = (const char*)(o["value"] | "");
  m.value.trim();
  m.profile = (const char*)(o["profile"] | "");
  m.volume = o["volume"] | -1;
  m.sleep = o["sleep"] | 0;
  if (m.music != "keep" && m.music != "genre" && m.music != "internet" && m.music != "station" && m.music != "radio" && m.music != "tv" &&
      m.music != "off")
    return err = "Unknown kind of music.", false;
  if (m.music != "keep" && m.music != "radio" && m.music != "tv" && m.music != "off" && !m.value.length()) return err = "Say what to play (a genre, a station…).", false;
  if (m.value.length() > 60 || m.profile.length() > 30) return err = "That's too long.", false;
  if (m.volume < -1 || m.volume > 100) m.volume = -1;
  if (m.sleep < 0 || m.sleep > 180) m.sleep = 0;
  m.vis = (const char*)(o["vis"] | "");
  if (m.vis.length() && (m.vis.length() > 24 || !validId(m.vis))) m.vis = "";
  m.links.clear();
  for (JsonObjectConst k : o["links"].as<JsonArrayConst>()) {
    halinks::Link l;
    l.id = (const char*)(k["id"] | "");
    l.on = k["on"] | true;
    if (!halinks::validEntity(l.id) || m.links.size() >= 8) continue;
    if (l.id.startsWith("scene.")) l.on = true;  // a scene has no off
    bool dup = false;
    for (auto& x : m.links) dup |= x.id == l.id;
    if (!dup) m.links.push_back(l);
  }
  m.linksOff = o["linksOff"] | true;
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

static void load(JsonArrayConst in) {
  list.clear();
  String err;
  for (JsonVariantConst o : in) {
    if (list.size() >= MAX_MOODS) break;
    Mood m;
    if (!fromJson(o, m, err)) continue;
    std::string owner = (const char*)(o["owner"] | "");
    if (!owner.empty() && !shantyman::validProfileId(owner)) continue;  // a restored backup is data
    m.owner = owner.c_str();
    m.shared = m.owner.isEmpty() || (o["shared"] | false);
    String id = o["id"] | "";
    bool ok = validId(id) && findId(id.c_str()) < 0;
    m.id = ok ? id : newId();
    list.push_back(m);
  }
}

void begin() {
  Guard g;
  File f = LittleFS.open(FILE_PATH, "r");
  JsonDocument d;
  if (f && !deserializeJson(d, f) && d.is<JsonArray>()) load(d.as<JsonArrayConst>());
  else list = builtIns();
  if (f) f.close();
  // Built-ins added in a later version (the holidays, v2) appear once; one removed later stays removed.
  Preferences p;
  p.begin("moods", false);
  if (p.getUChar("bv", 1) < 2) {
    bool added = false;
    for (auto& b : builtIns()) {
      if (findId(b.id.c_str()) >= 0 || list.size() >= MAX_MOODS || !nameFree(b.name, "", true, "")) continue;
      list.push_back(b);
      added = true;
    }
    if (added) persist();
    p.putUChar("bv", 2);
  }
  if (p.getUChar("bv", 1) < 3) {  // v3: built-in moods choose the display's visualizer
    bool changed = false;
    for (auto& m : list)
      if (m.owner.isEmpty() && !m.vis.length() && builtInId(m.id) && *builtInVis(m.id)) m.vis = builtInVis(m.id), changed = true;
    if (changed) persist();
    p.putUChar("bv", 3);
  }
  if (p.getUChar("bv", 1) < 4) {  // v4: the Movie mood (TV input, Cinema lights) appears once
    for (auto& b : builtIns())
      if (b.id == "movie" && findId("movie") < 0 && list.size() < MAX_MOODS && nameFree(b.name, "", true, "")) {
        b.vis = builtInVis(b.id);
        list.push_back(b);
        persist();
      }
    p.putUChar("bv", 4);
  }
  if (p.getUChar("bv", 1) < 5) {  // v5: the Nightlight mood (dim lights, no sound) appears once
    for (auto& b : builtIns())
      if (b.id == "nightlight" && findId("nightlight") < 0 && list.size() < MAX_MOODS && nameFree(b.name, "", true, "")) {
        list.push_back(b);
        persist();
      }
    p.putUChar("bv", 5);
  }
  p.end();
}

int count() {
  Guard g;
  return list.size();
}
String name(int i) {
  Guard g;
  return i >= 0 && i < (int)list.size() ? list[i].name : String();
}

// A profile's own version of one of the radio's moods: its changed settings over the radio's.
static void overlay(Mood& m, JsonObjectConst o) {
  if (o.isNull()) return;
  if (o["scene"].is<const char*>()) m.scene = (const char*)o["scene"];
  if (o["music"].is<const char*>()) m.music = (const char*)o["music"], m.value = (const char*)(o["value"] | "");
  if (o["profile"].is<const char*>()) m.profile = (const char*)o["profile"];
  if (o["volume"].is<int>()) m.volume = o["volume"];
  if (o["sleep"].is<int>()) m.sleep = o["sleep"];
  if (o["vis"].is<const char*>()) m.vis = (const char*)o["vis"];
}
// What `now` changes in the radio's mood `base`, setting by setting (music and what to play are one).
static void diff(const Mood& base, const Mood& now, JsonObject out) {
  if (now.scene != base.scene) out["scene"] = now.scene;
  if (now.music != base.music || now.value != base.value) out["music"] = now.music, out["value"] = now.value;
  if (now.profile != base.profile) out["profile"] = now.profile;
  if (now.volume != base.volume) out["volume"] = now.volume;
  if (now.sleep != base.sleep) out["sleep"] = now.sleep;
  if (now.vis != base.vis) out["vis"] = now.vis;
}

bool applyId(const char* id, const Mine& mine, bool guest) {
  JsonDocument ov;  // the first profile's own versions (read before taking the lock)
  String pid = mine.empty() ? String() : String(mine[0].c_str());
  if (pid.length()) ovr::get(pid, ov);
  Guard g;
  int i = findId(id);
  if (i < 0 || !visible(list[i], mine)) return false;
  Mood m = list[i];  // a copy: applying can't be confused by an edit in between
  if (m.owner.isEmpty()) overlay(m, ov["mood"][m.id]);
  // "off": lights only. The radio turns off (or stays off) and the scene becomes its off look.
  // Otherwise it turns on first, so the scene becomes its on look.
  bool lightsOnly = m.music == "off";
  if (state.power == lightsOnly) cmd::setPower(!lightsOnly);  // ends the mood on now, if any
  if (cur < 0) {  // the lights before this mood (switching from one mood to another keeps the first's)
    beforeLook = captureLightLook();
    int s = scenes::current();
    const String* sid = s >= 0 ? scenes::idOf(s) : nullptr;
    beforeScene = sid ? *sid : String();
  }
  if (m.scene.length()) {
    // Its scene as its owner sees it (a profile's mood may use that profile's own scene).
    Mine who = mine;
    if (!m.owner.isEmpty()) who.push_back(m.owner.c_str());
    scenes::ensureBuiltIn(m.scene.c_str());
    scenes::applyId(m.scene.c_str(), who);
  }
  halinks::moodStarted(m.links, m.linksOff);  // after the power change, which ended the last mood
  if (lightsOnly) {
    cur = i;
    touchState();
    return true;
  }
  if (m.profile.length())
    for (size_t p = 0; p < profiles.size(); p++)
      if (profiles[p].name.equalsIgnoreCase(m.profile)) {
        cmd::selectProfile((int)p, pid);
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
  } else if (m.music == "tv") {  // the TV input; with none wired the mood still sets the lights and sound
    if (state.tvInput) cmd::selectSource(Source::Tv);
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

String save(JsonVariantConst o, const Mine& mine, bool admin, String& err) {
  Guard g;
  Mood m;
  if (!fromJson(o, m, err)) return "";
  String id = o["id"] | "";
  int i = id.length() ? findId(id.c_str()) : -1;
  if (id.length() && i < 0) return err = "That mood is gone.", "";
  // The radio's mood, saved by a profile: its own version (only what differs), unless an admin saves
  // it for everyone. Without profiles (no accounts) it's the radio's, as before.
  if (i >= 0 && list[i].owner.isEmpty() && !mine.empty() && !(admin && (o["everyone"] | false))) {
    JsonDocument d;
    diff(list[i], m, d.to<JsonObject>());
    String mid = list[i].id;
    ovr::setItem(mine[0].c_str(), "mood", mid, d.as<JsonObjectConst>());
    touchState(false);
    return mid;
  }
  if (i >= 0 && !mayEdit(list[i], mine, admin)) return err = "Only its owner (or an admin) can change that mood.", "";
  if (!admin) {  // switching devices in the house is for admins: members keep what an admin set
    m.links = i >= 0 ? list[i].links : std::vector<halinks::Link>();
    m.linksOff = i >= 0 ? list[i].linksOff : true;
  }
  m.owner = i >= 0 ? list[i].owner : String(mine.empty() ? "" : mine[0].c_str());
  m.shared = m.owner.isEmpty() || (i >= 0 ? list[i].shared : (o["shared"] | false));
  if (!nameFree(m.name, m.owner, m.shared, i >= 0 ? list[i].id : String())) return err = "There's already a mood called " + m.name + ".", "";
  if (i >= 0) {
    m.id = list[i].id;
    list[i] = m;
  } else {
    if (list.size() >= MAX_MOODS) return err = "That's the most moods the radio keeps (32).", "";
    m.id = newId();
    list.push_back(m);
    i = list.size() - 1;
  }
  persist();
  touchState();
  return list[i].id;
}

bool removeId(const char* id, const Mine& mine, bool admin, String& err) {
  Guard g;
  int i = findId(id);
  if (i < 0) return err = "That mood is gone.", false;
  if (!mayEdit(list[i], mine, admin)) return err = "Only its owner (or an admin) can remove that mood.", false;
  list.erase(list.begin() + i);
  if (cur == i) cur = -1;
  else if (cur > i) cur--;
  persist();
  touchState();
  return true;
}

bool setShared(const char* id, bool shared, const Mine& mine, bool admin, String& err) {
  Guard g;
  int i = findId(id);
  if (i < 0) return err = "That mood is gone.", false;
  if (list[i].owner.isEmpty()) return err = "The radio's moods are for everyone already.", false;
  if (!mayEdit(list[i], mine, admin)) return err = "Only its owner (or an admin) can share that mood.", false;
  if (shared && !nameFree(list[i].name, list[i].owner, true, list[i].id))
    return err = "Everyone already has a mood called " + list[i].name + ". Rename yours first.", false;
  list[i].shared = shared;
  persist();
  touchState();
  return true;
}

void dropOwner(const char* owner) {
  Guard g;
  String o = owner;
  size_t before = list.size();
  for (int i = (int)list.size() - 1; i >= 0; i--)
    if (list[i].owner == o) {
      list.erase(list.begin() + i);
      if (cur == i) cur = -1;
      else if (cur > i) cur--;
    }
  if (list.size() != before) persist();
}

void reset() {  // the radio's moods back to the built-ins; profiles keep theirs
  Guard g;
  std::vector<Mood> theirs;
  for (auto& x : list)
    if (!x.owner.isEmpty()) theirs.push_back(x);
  list = builtIns();
  for (auto& x : theirs)
    if (list.size() < MAX_MOODS) {
      if (x.shared && !nameFree(x.name, x.owner, true, x.id)) x.shared = false;  // a built-in has its name: keep it private
      list.push_back(x);
    }
  cur = -1;
  persist();
  touchState();
}

void addStatus(JsonObject o) {
  Guard g;
  JsonArray a = o["list"].to<JsonArray>();
  for (auto& m : list)
    if (m.owner.isEmpty() || m.shared) toJson(m, a.add<JsonObject>(), true);
  o["current"] = cur >= 0 && cur < (int)list.size() ? list[cur].id : String();
}

void mineJson(const Mine& mine, JsonArray out) {
  Guard g;
  for (auto& m : list)
    if (!m.owner.isEmpty() && !m.shared && isMine(m.owner, mine)) toJson(m, out.add<JsonObject>(), true);
}

void forVoice(JsonArray everyone, JsonObject byProfile) {
  Guard g;
  for (auto& m : list) {
    bool all = m.owner.isEmpty() || m.shared;
    JsonArray a = all ? everyone : (byProfile[m.owner].is<JsonArray>() ? byProfile[m.owner].as<JsonArray>() : byProfile[m.owner].to<JsonArray>());
    JsonObject x = a.add<JsonObject>();
    x["id"] = m.id;
    x["name"] = m.name;
  }
}

void exportJson(JsonArray out) {
  Guard g;
  for (auto& m : list) toJson(m, out.add<JsonObject>(), true);
}

void restore(JsonArrayConst in) {
  Guard g;
  load(in);
  cur = -1;
  persist();
}

}  // namespace moods

namespace moods {
// Lights back to how they were; Home Assistant devices it turned on go back off (if it says so).
// Music, volume, the profile and a sleep timer stay as they are.
static void restoreLights() {
  applyLightLook(beforeLook);
  scenes::setCurrentId(beforeScene);
}
bool end() {
  Guard g;
  if (cur < 0) return false;
  cur = -1;
  restoreLights();
  halinks::moodEnded();
  touchState();
  return true;
}
void powerChanging() {
  Guard g;
  if (cur < 0) return;
  cur = -1;
  restoreLights();  // before the on and off looks trade places, so the mood's look isn't kept
}
String currentId() { return cur >= 0 && cur < (int)list.size() ? list[cur].id : String(); }
String stepId(int dir) {
  std::vector<int> ok;
  struct tm t;
  bool haveDate = getLocalTime(&t, 0);
  for (int i = 0; i < (int)list.size(); i++) {
    const Mood& m = list[i];
    if (!(m.owner.isEmpty() || m.shared)) continue;  // a profile's private mood: not from a shared knob
    shantyman::HolidaySeason hs;
    if (haveDate && shantyman::holidaySeason(m.id.c_str(), hs) && !shantyman::inSeason(hs, t.tm_mon + 1, t.tm_mday)) continue;
    ok.push_back(i);
  }
  if (ok.empty()) return String();
  int at = -1;
  for (int k = 0; k < (int)ok.size(); k++) if (ok[k] == cur) at = k;
  int n = (int)ok.size(), next = at < 0 ? (dir > 0 ? 0 : n - 1) : ((at + (dir > 0 ? 1 : -1)) % n + n) % n;
  return list[ok[next]].id;
}
}  // namespace moods
