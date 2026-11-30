#include "light_scenes.h"

#include <esp_random.h>

#include <LittleFS.h>
#include <Preferences.h>

#include <vector>

#include "ambient.h"
#include "app_state.h"
#include "light_fx.h"
#include "hub_logic.h"

#include <string>
#include <vector>

namespace scenes {

// Read by the web server's task (each screen's own scenes and moods), changed by the main loop.
static SemaphoreHandle_t mu = nullptr;
struct Guard {
  Guard() {
    if (!mu) mu = xSemaphoreCreateRecursiveMutex();
    xSemaphoreTakeRecursive(mu, portMAX_DELAY);
  }
  ~Guard() { xSemaphoreGiveRecursive(mu); }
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
  list.push_back(withBack(builtIn("Fireside", 170, 140, 0x9A2800A0, 0x60180080, F::Flicker, 45, 40), 130, 0x9A2800A0, F::Flicker, 45, 40));
  list.push_back(withBack(builtIn("Party", 255, 220, 0xFF00C000, 0x0000FF40, F::ColorCycle, 100, 70), 220, 0x0000FF40, F::ColorCycle, 100, 70));
  list.push_back(withBack(builtIn("Rainbow", 220, 180, 0xFFFFFF00, 0x000000FF, F::Rainbow, 100, 50), 200, 0xFFFFFF00, F::Rainbow, 100, 30));
  // Velvet: low deep red and magenta, breathing slowly.
  list.push_back(withBack(builtIn("Velvet", 70, 35, 0xB0001800, 0x70002C00, F::Breathe, 55, 18), 70, 0x90002400, F::Breathe, 55, 18));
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
  File f = LittleFS.open(FILE_PATH, "w");
  if (f) {
    serializeJson(d, f);
    f.close();
  }
  Preferences p;
  p.begin("scenes", false);
  p.putChar("cur", cur);
  p.end();
}

void begin() {
  Guard g;
  File f = LittleFS.open(FILE_PATH, "r");
  JsonDocument d;
  if (f && !deserializeJson(d, f) && d.is<JsonArray>() && d.size()) importJson(d.as<JsonArrayConst>());
  else defaults();
  if (f) f.close();
  Preferences p;
  p.begin("scenes", true);
  cur = p.getChar("cur", -1);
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

bool apply(int i) {
  Guard g;
  if (i < 0 || i >= (int)list.size()) return false;
  const Scene& s = list[i];
  state.brightness = s.brightness;
  state.drawerBright = s.drawerBright;
  state.drawerLight = s.drawerLight;
  memcpy(state.ledColor, s.color, sizeof s.color);
  memcpy(state.ledFx, s.fx, sizeof s.fx);
  memcpy(state.ledFxAmt, s.amt, sizeof s.amt);
  memcpy(state.ledFxSpeed, s.spd, sizeof s.spd);
  for (int a = 0; a < AMB_COUNT; a++) {
    bool always = state.amb[a].always;  // a setting, not part of the look
    state.amb[a] = s.amb[a];
    state.amb[a].always = always;
  }
  cur = i;
  persist();
  touchState();
  return true;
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
  Guard g;
  int i = findId(id);
  return i >= 0 && visible(list[i], mine) && apply(i);
}

// A profile's scene: its owner (active on the screen) or an admin. The radio's: members and admins.
static bool mayEdit(const Scene& s, const Mine& mine, bool admin) { return admin || s.owner.isEmpty() || isMine(s.owner, mine); }

// The current look saved as a new scene (owned by mine[0], or the radio's if there's no profile),
// or over scene `id`. Returns the id, or "" with a reason.
String save(const char* n, const char* id, const Mine& mine, bool shared, bool admin, String& err) {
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
  for (const char* b : {"classic", "warm-glow", "night", "fireside", "party", "rainbow", "velvet"})
    if (id == b) return true;
  return false;
}
static void item(const Scene& s, JsonArray a) {
  JsonObject x = a.add<JsonObject>();
  x["id"] = s.id;
  x["name"] = s.name;
  if (s.owner.isEmpty() && builtInId(s.id)) x["builtIn"] = true;
  if (!s.owner.isEmpty()) {
    x["owner"] = s.owner;
    x["shared"] = s.shared;
  }
}
void addStatus(JsonObject o) {  // what everyone sees: the radio's scenes and shared ones
  Guard g;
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
const String* idOf(int i) {
  Guard g;
  return i >= 0 && i < (int)list.size() ? &list[i].id : nullptr;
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
    // Scenes saved before a glow existed have it off.
    for (int a = 0; a < AMB_COUNT; a++) {
      s.amb[a].on = false;
      if (o[ambName(a)].is<JsonObjectConst>()) s.amb[a].fromJson(o[ambName(a)]);
    }
    next.push_back(s);
  }
  if (!next.empty()) list = next;
  else defaults();
}

}  // namespace scenes
