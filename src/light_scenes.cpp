#include "light_scenes.h"

#include <LittleFS.h>
#include <Preferences.h>

#include <vector>

#include "ambient.h"
#include "app_state.h"
#include "light_fx.h"

namespace scenes {

struct Scene {
  String name;
  uint8_t brightness = 180, drawerBright = 160;
  bool drawerLight = true;
  uint32_t color[7][2];
  uint8_t fx[7], amt[7], spd[7];
  AmbientLight amb[AMB_COUNT];  // back-wall and floor glows (their `always` isn't part of a scene)
};
static std::vector<Scene> list;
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
static void defaults() { list = builtIns(); }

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

int count() { return list.size(); }
String name(int i) { return i >= 0 && i < (int)list.size() ? list[i].name : String(); }
int current() { return cur; }

bool apply(int i) {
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
bool ensureBuiltIn(const char* n) {
  for (auto& x : list)
    if (x.name.equalsIgnoreCase(n)) return true;
  if (list.size() >= 16) return false;
  for (auto& b : builtIns())
    if (b.name.equalsIgnoreCase(n)) {
      list.push_back(b);
      persist();
      return true;
    }
  return false;
}

bool applyByName(const char* n) {
  for (int i = 0; i < (int)list.size(); i++)
    if (list[i].name.equalsIgnoreCase(n)) return apply(i);
  return false;
}

bool save(const char* n) {
  String nm = n;
  nm.trim();
  if (!nm.length() || nm.length() > 30) return false;
  Scene s = capture(nm.c_str());
  for (int i = 0; i < (int)list.size(); i++)
    if (list[i].name.equalsIgnoreCase(nm)) {
      list[i] = s;
      cur = i;
      persist();
      touchState(false);
      return true;
    }
  if (list.size() >= 16) return false;
  list.push_back(s);
  cur = list.size() - 1;
  persist();
  touchState(false);
  return true;
}

bool remove(int i) {
  if (i < 0 || i >= (int)list.size() || list.size() <= 1) return false;
  list.erase(list.begin() + i);
  if (cur == i) cur = -1;
  else if (cur > i) cur--;
  persist();
  touchState(false);
  return true;
}

void reset() {
  defaults();
  cur = -1;
  persist();
  touchState(false);
}

void changed() {
  if (cur < 0) return;
  cur = -1;
  Preferences p;
  p.begin("scenes", false);
  p.putChar("cur", -1);
  p.end();
}

void addStatus(JsonObject o) {
  JsonArray a = o["list"].to<JsonArray>();
  for (auto& s : list) a.add(s.name);
  o["current"] = cur;
}

void exportJson(JsonArray out) {
  for (auto& s : list) {
    JsonObject o = out.add<JsonObject>();
    o["name"] = s.name;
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
  importJson(in);
  cur = -1;
  persist();
  touchState(false);
}

void importJson(JsonArrayConst in) {
  std::vector<Scene> next;
  for (JsonObjectConst o : in) {
    if (next.size() >= 16) break;
    Scene s = capture(o["name"] | "Scene");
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
