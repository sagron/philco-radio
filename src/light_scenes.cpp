#include "light_scenes.h"
#include "overrides.h"
#include "holidays.h"

#include <esp_random.h>

#include <LittleFS.h>
#include <Preferences.h>

#include <vector>

#include "ambient.h"
#include "app_state.h"
#include "light_fx.h"
#include "hub_logic.h"
#include "mem.h"
#include "settings.h"

#include <string>
#include <vector>

namespace scenes {

// Read by the web server's task (each screen's own scenes and moods), changed by the main loop.
static SemaphoreHandle_t lock() {
  static SemaphoreHandle_t m = mem::mustLock("light scenes (lock)", true);
  return m;
}
struct Guard {
  Guard() { xSemaphoreTakeRecursive(lock(), portMAX_DELAY); }
  ~Guard() { xSemaphoreGiveRecursive(lock()); }
};

struct Scene {
  String id;           // never changes: commands, moods and voice devices use it (renaming is safe)
  String name;
  String owner;        // "" = the radio's (built-in or saved for everyone); else the profile that saved it
  bool shared = true;  // a profile's scene, shared with everyone on the radio (guests too)
  uint8_t brightness = 180, drawerBright = 160;
  bool drawerLight = true;
  uint32_t color[7][2];
  uint8_t fx[7], amt[7], spd[7];
  AmbientLight amb[AMB_COUNT];  // back-wall and floor glows (their `always` isn't part of a scene)
};
static std::vector<Scene> list;
static void lookToJson(const Scene& s, JsonObject o);
static void lookFromJson(Scene& s, JsonObjectConst o);
static void lookDiff(const Scene& base, const Scene& now, JsonObject out);
static const size_t MAX_SCENES = 32;
using Mine = std::vector<std::string>;
static bool isMine(const String& owner, const Mine& mine) {
  for (auto& p : mine)
    if (owner == p.c_str()) return true;
  return false;
}
static bool visible(const Scene& s, const Mine& mine) { return s.owner.isEmpty() || s.shared || isMine(s.owner, mine); }
static int findId(const char* id) {
  for (int i = 0; i < (int)list.size(); i++)
    if (list[i].id == id) return i;
  return -1;
}
// Names are unique within what anyone can see (voice picks by name), ignoring case and spaces.
static String key(const String& n) {
  String k;
  for (char c : n)
    if (c != ' ') k += (char)tolower(c);
  return k;
}
// Is `name` free for an item owned by `owner` (shared or not), other than `except`? Something
// everyone sees must not match any name; a profile's own only names everyone sees and its own.
static bool nameFree(const String& name, const String& owner, bool shared, const String& except) {
  bool everyone = owner.isEmpty() || shared;
  String k = key(name);
  for (auto& x : list) {
    if (x.id == except || key(x.name) != k) continue;
    bool theirsEveryone = x.owner.isEmpty() || x.shared;
    if (everyone || theirsEveryone || x.owner == owner) return false;
  }
  return true;
}
static int cur = -1;
static String defId = "classic";  // the look chosen when the selected one is tapped
static const char* FILE_PATH = "/lightscenes.json";

static Scene capture(const char* name) {
  Scene s;
  s.name = name;
  s.brightness = state.brightness;
  s.drawerBright = state.drawerBright;
  s.drawerLight = state.drawerLight;
  memcpy(s.color, state.ledColor, sizeof s.color);
  memcpy(s.fx, state.ledFx, sizeof s.fx);
  memcpy(s.amt, state.ledFxAmt, sizeof s.amt);
  memcpy(s.spd, state.ledFxSpeed, sizeof s.spd);
  for (int a = 0; a < AMB_COUNT; a++) s.amb[a] = state.amb[a];
  return s;
}

// The built-in looks. Modes: FM, AM, SW, Phono, Bluetooth, other, radio off.
static Scene builtIn(const char* name, uint8_t bright, uint8_t drawer, uint32_t dial, uint32_t cab, shantyman::LightFx fx,
                     uint8_t amt = 60, uint8_t spd = 50, bool useDefaults = false) {
  Scene s;
  s.name = name;
  s.brightness = bright;
  s.drawerBright = drawer;
  for (int m = 0; m < 7; m++) {
    s.color[m][0] = useDefaults ? LED_COLOR_DEFAULTS[m][0] : (m == 6 ? 0 : dial);
    s.color[m][1] = useDefaults ? LED_COLOR_DEFAULTS[m][1] : cab;
    s.fx[m] = m == 6 ? 0 : (uint8_t)fx;
    s.amt[m] = amt;
    s.spd[m] = spd;
  }
  return s;
}

// The back-wall and floor glows for a built-in scene; left out (as in Classic) they stay off.
// The floor glow follows the back wall's look, a little dimmer.
static Scene withBack(Scene s, uint8_t bright, uint32_t color, shantyman::LightFx fx, uint8_t amt = 60, uint8_t spd = 50) {
  for (int a = 0; a < AMB_COUNT; a++) {
    AmbientLight& L = s.amb[a];
    L.on = true;
    L.bright = a == AMB_FLOOR ? bright * 3 / 4 : bright;
    L.color = color;
    L.fx = (uint8_t)fx;
    L.amt = amt;
    L.spd = spd;
  }
  return s;
}

static std::vector<Scene> builtIns() {
  using F = shantyman::LightFx;
  std::vector<Scene> list;
  list.push_back(builtIn("Classic", 180, 160, 0, 0, F::Steady, 60, 50, true));
  // Classic: the radio as it was, no back-wall or floor glow. The others light the wall behind it
  // and the floor under it too.
  list.push_back(withBack(builtIn("Warm glow", 200, 170, 0x2A0A00FF, 0x20080AFF, F::Steady), 140, 0x2A0A00FF, F::Steady));
  list.push_back(withBack(builtIn("Night", 40, 40, 0x300C0028, 0x18060020, F::Steady), 45, 0x40100030, F::Steady));
  // Nightlight (the Nightlight mood, with the radio off): the dial and the glows low and warm, the
  // drawer lamp off. Unlike the others its dial also lights in the "Radio off" mode.
  {
    Scene n = withBack(builtIn("Nightlight", 28, 0, 0x2A0C0018, 0, F::Steady), 30, 0x2A0C0018, F::Steady);
    n.color[6][0] = 0x2A0C0018;
    n.drawerLight = false;
    list.push_back(n);
  }
  list.push_back(withBack(builtIn("Fireside", 170, 140, 0x9A2800A0, 0x60180080, F::Flicker, 45, 40), 130, 0x9A2800A0, F::Flicker, 45, 40));
  list.push_back(withBack(builtIn("Party", 255, 220, 0xFF00C000, 0x0000FF40, F::ColorCycle, 100, 70), 220, 0x0000FF40, F::ColorCycle, 100, 70));
  list.push_back(withBack(builtIn("Rainbow", 220, 180, 0xFFFFFF00, 0x000000FF, F::Rainbow, 100, 50), 200, 0xFFFFFF00, F::Rainbow, 100, 30));
  // Velvet: low deep red and magenta, breathing slowly.
  list.push_back(withBack(builtIn("Velvet", 70, 35, 0xB0001800, 0x70002C00, F::Breathe, 55, 18), 70, 0x90002400, F::Breathe, 55, 18));
  // Holidays (offered up front in their season, see holidays.cpp). Colors are 0xRRGGBBWW.
  // Christmas: red dial twinkling, green cabinet, green glow twinkling behind.
  list.push_back(withBack(builtIn("Christmas", 200, 170, 0xD0000000, 0x00A00000, F::Twinkle, 70, 40), 160, 0x00A00010, F::Twinkle, 60, 35));
  // Hanukkah: blue and white, slow and calm.
  list.push_back(withBack(builtIn("Hanukkah", 190, 170, 0x0030FF00, 0x000000C0, F::Breathe, 40, 25), 150, 0x0020C040, F::Twinkle, 45, 25));
  // New Year: gold sparkle, white glitter behind.
  list.push_back(withBack(builtIn("New Year", 240, 200, 0xFFA00020, 0x000000FF, F::Twinkle, 90, 80), 210, 0x000000FF, F::Twinkle, 100, 80));
  // Valentine: pink breathing, deep red behind.
  list.push_back(withBack(builtIn("Valentine", 150, 110, 0xFF105000, 0xC0002000, F::Breathe, 55, 25), 120, 0xC0001800, F::Breathe, 55, 25));
  // Shamrock: green waves, bright green drifting behind.
  list.push_back(withBack(builtIn("Shamrock", 210, 170, 0x00C00000, 0x20FF0000, F::Wave, 60, 45), 170, 0x00FF2000, F::Drift, 60, 40));
  // Fireworks: red chasing over a blue cabinet, white and blue bursts behind.
  list.push_back(withBack(builtIn("Fireworks", 240, 200, 0xFF000000, 0x0000FF00, F::Chase, 90, 70), 220, 0x0000FF30, F::Twinkle, 100, 85));
  // Halloween: flickering orange, purple behind.
  list.push_back(withBack(builtIn("Halloween", 170, 120, 0xFF400000, 0x6000A000, F::Flicker, 70, 55), 140, 0x7000C000, F::Flicker, 60, 45));
  // Cinema (the Movie mood): the dial barely lit, the drawer off, a low neutral-white glow on the wall
  // behind (bias lighting, kinder to the eyes than a dark room around a bright screen).
  list.push_back(withBack(builtIn("Cinema", 18, 0, 0x14100820, 0, F::Steady), 50, 0x08080AA0, F::Steady));
  // Harvest: warm amber, a low fire-like glow behind (Thanksgiving).
  list.push_back(withBack(builtIn("Harvest", 180, 150, 0xC0500020, 0x80300030, F::Drift, 35, 25), 130, 0x9A3000A0, F::Flicker, 35, 30));
  return list;
}
static String slug(const String& n) {  // "Warm glow" → "warm-glow"
  String o;
  for (char c : n) o += isalnum((unsigned char)c) ? (char)tolower(c) : '-';
  return o;
}
static String newId() {
  char b[10];
  snprintf(b, sizeof b, "s%08lx", (unsigned long)esp_random());
  return b;
}
static void defaults() {
  list = builtIns();
  for (auto& x : list) x.id = slug(x.name);
}

static void persist() {
  JsonDocument d;
  exportJson(d.to<JsonArray>());
  settings::saveJson(FILE_PATH, d);
  Preferences p;
  p.begin("scenes", false);
  p.putChar("cur", cur);
  p.end();
}

void begin() {
  Guard g;
  JsonDocument d;
  if (!settings::loadJson(FILE_PATH, d) && d.is<JsonArray>() && d.size()) importJson(d.as<JsonArrayConst>());
  else defaults();
  Preferences p;
  p.begin("scenes", false);
  cur = p.getChar("cur", -1);
  defId = p.getString("def", "classic");
  // Built-ins added in a later version (the holidays v2, Cinema v3) appear once on radios that already
  // had a list; one an admin removed later stays removed.
  if (p.getUChar("bv", 1) < 3) {
    bool added = false;
    for (auto& b : builtIns()) {
      String id = slug(b.name);
      if (findId(id.c_str()) >= 0 || list.size() >= MAX_SCENES || !nameFree(b.name, "", true, "")) continue;
      b.id = id;
      list.push_back(b);
      added = true;
    }
    if (added) persist();
    p.putUChar("bv", 3);
  }
  p.end();
  if (cur >= (int)list.size()) cur = -1;
}

int count() {
  Guard g;
  return list.size();
}
String name(int i) {
  Guard g;
  return i >= 0 && i < (int)list.size() ? list[i].name : String();
}
int current() {
  Guard g;
  return cur;
}

// Show scene i, as `s` (the radio's, or a profile's version of it).
static bool show(int i, const Scene& s) {
  state.brightness = s.brightness;
  state.drawerBright = s.drawerBright;
  state.drawerLight = s.drawerLight;
  memcpy(state.ledColor, s.color, sizeof s.color);
  memcpy(state.ledFx, s.fx, sizeof s.fx);
  memcpy(state.ledFxAmt, s.amt, sizeof s.amt);
  memcpy(state.ledFxSpeed, s.spd, sizeof s.spd);
  for (int a = 0; a < AMB_COUNT; a++) {
    state.amb[a].setLook(s.amb[a]);  // the look only: the zone's setup and "always" are settings
  }
  cur = i;
  persist();
  touchState();
  return true;
}
bool apply(int i) {
  Guard g;
  if (i < 0 || i >= (int)list.size()) return false;
  return show(i, list[i]);
}

// A built-in look that isn't in the list (deleted, or saved before it existed) comes back.
bool ensureBuiltIn(const char* id) {
  Guard g;
  if (findId(id) >= 0) return true;
  if (list.size() >= MAX_SCENES) return false;
  for (auto& b : builtIns())
    if (slug(b.name) == id) {
      b.id = id;
      if (!nameFree(b.name, "", true, "")) return false;  // its name is taken now
      list.push_back(b);
      persist();
      return true;
    }
  return false;
}

bool applyId(const char* id, const Mine& mine) {
  JsonDocument ov;  // the first profile's own version of the radio's looks (read before taking the lock)
  if (!mine.empty()) ovr::get(mine[0].c_str(), ov);
  Guard g;
  int i = findId(id);
  if (i < 0 || !visible(list[i], mine)) return false;
  Scene s = list[i];
  if (s.owner.isEmpty() && ov["scene"][s.id].is<JsonObjectConst>()) lookFromJson(s, ov["scene"][s.id]);
  return show(i, s);
}

// A profile's scene: its owner (active on the screen) or an admin. The radio's: members and admins.
static bool mayEdit(const Scene& s, const Mine& mine, bool admin) { return admin || s.owner.isEmpty() || isMine(s.owner, mine); }

// The current look saved as a new scene (owned by mine[0], or the radio's if there's no profile),
// or over scene `id`. Returns the id, or "" with a reason.
String save(const char* n, const char* id, const Mine& mine, bool shared, bool admin, String& err, bool everyone) {
  {
    // The radio's look, saved by a profile: its own version (only what differs), unless an admin
    // saves it for everyone. Without profiles (no accounts) it's the radio's, as before.
    JsonDocument diff;
    String sid;
    {
      Guard g;
      int i = id && *id ? findId(id) : -1;
      if (i >= 0 && list[i].owner.isEmpty() && !mine.empty() && !(admin && everyone)) {
        lookDiff(list[i], capture(list[i].name.c_str()), diff.to<JsonObject>());
        sid = list[i].id;
        cur = i;
        persist();
      }
    }
    if (sid.length()) {
      ovr::setItem(mine[0].c_str(), "scene", sid, diff.as<JsonObjectConst>());
      touchState(false);
      return sid;
    }
  }
  Guard g;
  String nm = n;
  nm.trim();
  if (!nm.length() || nm.length() > 30 || nm.indexOf('"') >= 0) return err = "Names are 1–30 characters, no quotes.", "";
  int i = id && *id ? findId(id) : -1;
  if (id && *id && i < 0) return err = "That scene is gone.", "";
  if (i >= 0 && !mayEdit(list[i], mine, admin)) return err = "Only its owner (or an admin) can change that scene.", "";
  String owner = i >= 0 ? list[i].owner : String(mine.empty() ? "" : mine[0].c_str());
  bool sh = owner.isEmpty() || (i >= 0 ? list[i].shared : shared);
  if (!nameFree(nm, owner, sh, i >= 0 ? list[i].id : String())) return err = "There's already a scene called " + nm + ".", "";
  Scene s = capture(nm.c_str());
  s.owner = owner;
  s.shared = sh;
  if (i >= 0) {
    s.id = list[i].id;
    list[i] = s;
  } else {
    if (list.size() >= MAX_SCENES) return err = "That's the most scenes the radio keeps (32).", "";
    s.id = newId();
    list.push_back(s);
    i = list.size() - 1;
  }
  cur = i;
  persist();
  touchState(false);
  return list[i].id;
}

bool rename(const char* id, const char* n, const Mine& mine, bool admin, String& err) {
  Guard g;
  int i = findId(id);
  String nm = n;
  nm.trim();
  if (i < 0) return err = "That scene is gone.", false;
  if (!mayEdit(list[i], mine, admin)) return err = "Only its owner (or an admin) can rename that scene.", false;
  if (!nm.length() || nm.length() > 30 || nm.indexOf('"') >= 0) return err = "Names are 1–30 characters, no quotes.", false;
  if (!nameFree(nm, list[i].owner, list[i].shared, list[i].id)) return err = "There's already a scene called " + nm + ".", false;
  list[i].name = nm;
  persist();
  touchState(false);
  return true;
}

bool removeId(const char* id, const Mine& mine, bool admin, String& err) {
  Guard g;
  int i = findId(id);
  if (i < 0) return err = "That scene is gone.", false;
  if (!mayEdit(list[i], mine, admin)) return err = "Only its owner (or an admin) can remove that scene.", false;
  if (list.size() <= 1) return err = "The radio keeps at least one scene.", false;
  list.erase(list.begin() + i);
  if (cur == i) cur = -1;
  else if (cur > i) cur--;
  persist();
  touchState(false);
  return true;
}

bool setShared(const char* id, bool shared, const Mine& mine, bool admin, String& err) {
  Guard g;
  int i = findId(id);
  if (i < 0) return err = "That scene is gone.", false;
  if (list[i].owner.isEmpty()) return err = "The radio's scenes are for everyone already.", false;
  if (!mayEdit(list[i], mine, admin)) return err = "Only its owner (or an admin) can share that scene.", false;
  if (shared && !nameFree(list[i].name, list[i].owner, true, list[i].id))
    return err = "Everyone already has a scene called " + list[i].name + ". Rename yours first.", false;
  list[i].shared = shared;
  persist();
  touchState(false);
  return true;
}

void dropOwner(const char* owner) {  // a profile was removed: its scenes go with it
  Guard g;
  String o = owner;
  size_t before = list.size();
  for (int i = (int)list.size() - 1; i >= 0; i--)
    if (list[i].owner == o) {
      list.erase(list.begin() + i);
      if (cur == i) cur = -1;
      else if (cur > i) cur--;
    }
  if (list.empty()) defaults();
  if (list.size() != before) persist();
}

void reset() {  // the radio's scenes back to the built-ins; profiles keep theirs
  Guard g;
  std::vector<Scene> theirs;
  for (auto& x : list)
    if (!x.owner.isEmpty()) theirs.push_back(x);
  defaults();
  for (auto& x : theirs)  // a profile's scene whose name a built-in now uses stays, private
    if (list.size() < MAX_SCENES) {
      if (x.shared && !nameFree(x.name, x.owner, true, x.id)) x.shared = false;
      list.push_back(x);
    }
  cur = -1;
  persist();
  touchState(false);
}

void setCurrentId(const String& id) {
  Guard g;
  int i = id.length() ? findId(id.c_str()) : -1;
  if (i < 0) { changed(); return; }
  cur = i;
  persist();
}

void changed() {
  Guard g;
  if (cur < 0) return;
  cur = -1;
  Preferences p;
  p.begin("scenes", false);
  p.putChar("cur", -1);
  p.end();
}

static bool builtInId(const String& id) {
  for (const char* b : {"classic", "warm-glow", "night", "fireside", "party", "rainbow", "velvet", "christmas", "hanukkah", "new-year",
                        "valentine", "shamrock", "fireworks", "halloween", "harvest"})
    if (id == b) return true;
  return false;
}
// A scene's look as JSON (the file's and backups' format; a profile's changes use the same keys).
static void lookToJson(const Scene& s, JsonObject o) {
  o["bright"] = s.brightness;
  o["drawer"] = s.drawerLight;
  o["drawerBright"] = s.drawerBright;
  JsonArray c = o["colors"].to<JsonArray>(), fx = o["fx"].to<JsonArray>(), amt = o["amt"].to<JsonArray>(), spd = o["spd"].to<JsonArray>();
  for (int m = 0; m < 7; m++) {
    JsonArray p = c.add<JsonArray>();
    p.add(s.color[m][0]);
    p.add(s.color[m][1]);
    fx.add(shantyman::lightFxName((shantyman::LightFx)s.fx[m]));
    amt.add(s.amt[m]);
    spd.add(s.spd[m]);
  }
  for (int a = 0; a < AMB_COUNT; a++) s.amb[a].toJson(o[ambName(a)].to<JsonObject>(), false);
}
// Only the keys present change: a profile's changes overlay the radio's look this way.
static void lookFromJson(Scene& s, JsonObjectConst o) {
  s.brightness = o["bright"] | s.brightness;
  s.drawerLight = o["drawer"] | s.drawerLight;
  s.drawerBright = o["drawerBright"] | s.drawerBright;
  for (int m = 0; m < 7; m++) {
    if (o["colors"][m].is<JsonArrayConst>()) {
      s.color[m][0] = o["colors"][m][0] | s.color[m][0];
      s.color[m][1] = o["colors"][m][1] | s.color[m][1];
    }
    shantyman::LightFx f;
    if (shantyman::lightFxFromName(o["fx"][m] | "", f)) s.fx[m] = (uint8_t)f;
    s.amt[m] = o["amt"][m] | s.amt[m];
    s.spd[m] = o["spd"][m] | s.spd[m];
  }
  for (int a = 0; a < AMB_COUNT; a++)
    if (o[ambName(a)].is<JsonObjectConst>()) s.amb[a].fromJson(o[ambName(a)]);
}
// What a profile changed in look `base` to make `now`, setting by setting (see overrides.h):
// "bright", "drawer", "dial", "glow". Each changed setting is kept whole.
static void lookDiff(const Scene& base, const Scene& now, JsonObject out) {
  JsonDocument a, b;
  lookToJson(base, a.to<JsonObject>());
  lookToJson(now, b.to<JsonObject>());
  auto same = [&](const char* k) {
    String x, y;
    serializeJson(a[k], x);
    serializeJson(b[k], y);
    return x == y;
  };
  auto group = [&](std::initializer_list<const char*> keys) {
    bool changed = false;
    for (auto k : keys) changed |= !same(k);
    if (changed)
      for (auto k : keys) out[k].set(b[k]);
  };
  group({"bright"});
  group({"drawer", "drawerBright"});
  group({"colors", "fx", "amt", "spd"});
  bool glow = false;
  for (int a2 = 0; a2 < AMB_COUNT; a2++) glow |= !same(ambName(a2));
  if (glow)
    for (int a2 = 0; a2 < AMB_COUNT; a2++) out[ambName(a2)].set(b[ambName(a2)]);
}

static void addSeason(const Scene& s, JsonObject x) {  // holiday scenes: when they're offered up front
  shantyman::HolidaySeason h;
  if (s.owner.isEmpty() && shantyman::holidaySeason(s.id.c_str(), h)) x["season"] = String(h.from) + "-" + String(h.to);
}
static void item(const Scene& s, JsonArray a) {
  JsonObject x = a.add<JsonObject>();
  x["id"] = s.id;
  x["name"] = s.name;
  if (s.owner.isEmpty() && builtInId(s.id)) x["builtIn"] = true;
  addSeason(s, x);
  if (!s.owner.isEmpty()) {
    x["owner"] = s.owner;
    x["shared"] = s.shared;
  }
}
bool setDefault(const char* id, String& err, const String& forProfile) {
  Guard g;
  int i = findId(id);
  if (i < 0) return err = "That scene is gone.", false;
  if (forProfile.length()) {  // that profile's own default: any look it can see
    if (!list[i].owner.isEmpty() && !list[i].shared && list[i].owner != forProfile) return err = "That scene is gone.", false;
    ovr::setDefault(forProfile, "sceneDefault", list[i].id);
    touchState(false);
    return true;
  }
  if (!list[i].owner.isEmpty() && !list[i].shared) return err = "Share that scene first: the radio's default is for everyone.", false;
  defId = list[i].id;
  Preferences p;
  p.begin("scenes", false);
  p.putString("def", defId);
  p.end();
  touchState();
  return true;
}
String defaultId() {
  Guard g;
  int i = findId(defId.c_str());
  if (i >= 0 && (list[i].owner.isEmpty() || list[i].shared)) return defId;
  if (findId("classic") >= 0) return "classic";
  return list.empty() ? String() : list[0].id;
}
void addStatus(JsonObject o) {  // what everyone sees: the radio's scenes and shared ones
  Guard g;
  o["def"] = defaultId();
  JsonArray a = o["list"].to<JsonArray>();
  for (auto& s : list)
    if (s.owner.isEmpty() || s.shared) item(s, a);
  o["current"] = cur >= 0 && cur < (int)list.size() ? list[cur].id : String();
}
void mineJson(const Mine& mine, JsonArray out) {  // these profiles' own, not shared
  Guard g;
  for (auto& s : list)
    if (!s.owner.isEmpty() && !s.shared && isMine(s.owner, mine)) item(s, out);
}
// For Alexa and Google: [{id, name}] everyone's, and each profile's own under its id.
void forVoice(JsonArray everyone, JsonObject byProfile) {
  Guard g;
  for (auto& s : list) {
    bool all = s.owner.isEmpty() || s.shared;
    JsonArray a = all ? everyone : (byProfile[s.owner].is<JsonArray>() ? byProfile[s.owner].as<JsonArray>() : byProfile[s.owner].to<JsonArray>());
    JsonObject x = a.add<JsonObject>();
    x["id"] = s.id;
    x["name"] = s.name;
  }
}
String idOf(int i) {  // a copy: the list can change on another task once the lock is let go
  Guard g;
  return i >= 0 && i < (int)list.size() ? list[i].id : String();
}

void exportJson(JsonArray out) {
  Guard g;
  for (auto& s : list) {
    JsonObject o = out.add<JsonObject>();
    o["id"] = s.id;
    o["name"] = s.name;
    if (!s.owner.isEmpty()) {
      o["owner"] = s.owner;
      o["shared"] = s.shared;
    }
    lookToJson(s, o);
  }
}

void restore(JsonArrayConst in) {
  Guard g;
  importJson(in);
  cur = -1;
  persist();
  touchState(false);
}

void importJson(JsonArrayConst in) {
  Guard g;
  std::vector<Scene> next;
  for (JsonObjectConst o : in) {
    if (next.size() >= MAX_SCENES) break;
    Scene s = capture(o["name"] | "Scene");
    std::string owner = (const char*)(o["owner"] | "");
    if (!owner.empty() && !shantyman::validProfileId(owner)) continue;  // a restored backup is data
    s.owner = owner.c_str();
    s.shared = s.owner.isEmpty() || (o["shared"] | false);
    // Ids: kept if valid and unused; built-ins saved before ids get theirs; others a new one.
    String id = o["id"] | "";
    bool ok = id.length() > 0 && id.length() <= 20;
    for (char c : id) ok &= isalnum((unsigned char)c) || c == '-';
    for (auto& x : next) ok &= x.id != id;
    if (!ok && s.owner.isEmpty()) {
      for (auto& b : builtIns())
        if (b.name.equalsIgnoreCase(s.name)) id = slug(b.name), ok = true;
      for (auto& x : next) ok &= x.id != id;
    }
    s.id = ok ? id : newId();
    // Scenes saved before a glow existed have it off.
    for (int a = 0; a < AMB_COUNT; a++) s.amb[a].on = false;
    lookFromJson(s, o);
    next.push_back(s);
  }
  if (!next.empty()) list = next;
  else defaults();
}

}  // namespace scenes
