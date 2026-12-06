#include "overrides.h"
#include <LittleFS.h>
#include <map>
#include <vector>
#include "hub_logic.h"

namespace ovr {

static SemaphoreHandle_t mu;
struct Guard {
  Guard() { xSemaphoreTakeRecursive(mu, portMAX_DELAY); }
  ~Guard() { xSemaphoreGiveRecursive(mu); }
};
static std::map<String, JsonDocument> cache;  // read once per profile

static String path(const String& pid) { return "/ovr/" + pid + ".json"; }
static bool validPid(const String& pid) { return shantyman::validProfileId(pid.c_str()); }

static JsonDocument& docFor(const String& pid) {
  auto it = cache.find(pid);
  if (it != cache.end()) return it->second;
  JsonDocument& d = cache[pid];
  File f = LittleFS.open(path(pid).c_str(), "r");
  if (f) {
    if (deserializeJson(d, f) || !d.is<JsonObject>()) d.clear();
    f.close();
  }
  if (!d.is<JsonObject>()) d.to<JsonObject>();
  return d;
}

static void save(const String& pid) {
  JsonDocument& d = docFor(pid);
  // Empty sections go, and with nothing left the file goes.
  for (const char* k : {"mood", "scene", "sound"})
    if (d[k].is<JsonObject>() && d[k].as<JsonObject>().size() == 0) d.remove(k);
  if (d.as<JsonObject>().size() == 0) {
    LittleFS.remove(path(pid).c_str());
    return;
  }
  LittleFS.mkdir("/ovr");
  File f = LittleFS.open(path(pid).c_str(), "w");
  if (!f) return;
  serializeJson(d, f);
  f.close();
}

void begin() {
  if (!mu) mu = xSemaphoreCreateRecursiveMutex();
}

void get(const String& pid, JsonDocument& out) {
  Guard g;
  if (!validPid(pid)) {
    out.to<JsonObject>();
    return;
  }
  out.set(docFor(pid));
}

void setItem(const String& pid, const char* kind, const String& key, JsonObjectConst fields) {
  Guard g;
  if (!validPid(pid) || !key.length()) return;
  JsonDocument& d = docFor(pid);
  if (fields.isNull() || fields.size() == 0) {
    if (d[kind].is<JsonObject>()) d[kind].remove(key);
  } else {
    if (!d[kind].is<JsonObject>()) d[kind].to<JsonObject>();
    d[kind][key].set(fields);
  }
  save(pid);
}

void setDefault(const String& pid, const char* which, const String& value) {
  Guard g;
  if (!validPid(pid)) return;
  JsonDocument& d = docFor(pid);
  if (value.length()) d[which] = value;
  else d.remove(which);
  save(pid);
}

// The stored keys one setting covers. A light look's settings: "bright", "drawer" (on and how
// bright), "dial" (the dial and cabinet colours and effects), "glow" (the back-wall and floor glows).
static bool covers(const char* kind, const char* field, const char* k) {
  if (!strcmp(kind, "mood") && !strcmp(field, "music")) return !strcmp(k, "music") || !strcmp(k, "value");
  if (!strcmp(kind, "scene")) {
    static const char* const dial[] = {"colors", "fx", "amt", "spd"};
    bool isDial = false;
    for (auto x : dial) isDial |= !strcmp(k, x);
    bool isDrawer = !strcmp(k, "drawer") || !strcmp(k, "drawerBright");
    if (!strcmp(field, "dial")) return isDial;
    if (!strcmp(field, "drawer")) return isDrawer;
    if (!strcmp(field, "glow")) return !isDial && !isDrawer && strcmp(k, "bright");
  }
  return !strcmp(field, k);
}

bool reset(const String& pid, const char* kind, const String& key, const char* field) {
  Guard g;
  if (!validPid(pid)) return false;
  JsonDocument& d = docFor(pid);
  if (!strcmp(kind, "default")) {
    if (key != "sceneDefault" && key != "soundDefault") return false;
    if (!d[key].is<const char*>()) return false;
    d.remove(key);
    save(pid);
    return true;
  }
  if (!d[kind][key].is<JsonObject>()) return false;
  JsonObject item = d[kind][key];
  bool any = false;
  if (!field || !*field) {
    d[kind].remove(key);
    any = true;
  } else {
    std::vector<String> drop;
    for (JsonPair kv : item)
      if (covers(kind, field, kv.key().c_str())) drop.push_back(kv.key().c_str());
    for (auto& k : drop) item.remove(k), any = true;
    if (item.size() == 0) d[kind].remove(key);
  }
  if (any) save(pid);
  return any;
}

void renameSound(const String& from, const String& to) {
  Guard g;
  // Every profile's file, not just the ones read so far.
  File dir = LittleFS.open("/ovr");
  std::vector<String> pids;
  if (dir && dir.isDirectory())
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
      String n = f.name();
      int s = n.lastIndexOf('/');
      if (s >= 0) n = n.substring(s + 1);
      if (n.endsWith(".json")) pids.push_back(n.substring(0, n.length() - 5));
    }
  for (auto& pid : pids) {
    if (!validPid(pid)) continue;
    JsonDocument& d = docFor(pid);
    bool changed = false;
    if (d["sound"][from].is<JsonObject>()) {
      if (to.length()) d["sound"][to].set(d["sound"][from]);
      d["sound"].remove(from);
      changed = true;
    }
    if (d["soundDefault"] == from) {
      if (to.length()) d["soundDefault"] = to;
      else d.remove("soundDefault");
      changed = true;
    }
    if (changed) save(pid);
  }
}

void drop(const String& pid) {
  Guard g;
  cache.erase(pid);
  if (validPid(pid)) LittleFS.remove(path(pid).c_str());
}

void exportJson(JsonObject out) {
  Guard g;
  File dir = LittleFS.open("/ovr");
  if (!dir || !dir.isDirectory()) return;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    String n = f.name();
    int s = n.lastIndexOf('/');
    if (s >= 0) n = n.substring(s + 1);
    if (!n.endsWith(".json")) continue;
    String pid = n.substring(0, n.length() - 5);
    if (validPid(pid)) out[pid].set(docFor(pid));
  }
}

void importJson(JsonObjectConst in) {
  Guard g;
  File dir = LittleFS.open("/ovr");
  std::vector<String> old;
  if (dir && dir.isDirectory())
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) old.push_back(String("/ovr/") + f.name());
  for (auto& p : old) LittleFS.remove(p.c_str());
  cache.clear();
  for (JsonPairConst kv : in) {
    String pid = kv.key().c_str();
    if (!validPid(pid) || !kv.value().is<JsonObjectConst>()) continue;
    cache[pid].set(kv.value());
    save(pid);
  }
}

}  // namespace ovr
