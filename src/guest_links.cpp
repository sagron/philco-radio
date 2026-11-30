#include "guest_links.h"

#include <LittleFS.h>
#include <esp_random.h>
#include <time.h>

#include "hub_logic.h"

namespace guestlinks {

struct Link {
  String id, name, key;
  uint32_t created = 0, expires = 0;  // epoch seconds; expires 0 = never
};

static std::vector<Link> links;
static SemaphoreHandle_t mu;  // the HTTPS task checks codes while the main task edits the list
struct Guard {
  Guard() { xSemaphoreTake(mu, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(mu); }
};

static uint32_t now() {
  time_t t = time(nullptr);
  return t > 1700000000 ? (uint32_t)t : 0;
}

static String randomText(int n) {
  const char* abc = "abcdefghjkmnpqrstuvwxyz23456789";
  String s;
  for (int i = 0; i < n; i++) s += abc[esp_random() % 31];
  return s;
}

static bool live(const Link& l, uint32_t t) { return !l.expires || !t || l.expires > t; }

static void save() {  // caller holds the lock
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  for (auto& l : links) {
    JsonObject o = a.add<JsonObject>();
    o["id"] = l.id;
    o["n"] = l.name;
    o["k"] = l.key;
    o["c"] = l.created;
    o["e"] = l.expires;
  }
  File f = LittleFS.open("/guestlinks.json.tmp", "w");
  if (!f) return;
  serializeJson(d, f);
  f.close();
  LittleFS.rename("/guestlinks.json.tmp", "/guestlinks.json");
}

void load() {
  if (!mu) mu = xSemaphoreCreateMutex();
  Guard g;
  links.clear();
  File f = LittleFS.open("/guestlinks.json", "r");
  if (!f) return;
  JsonDocument d;
  if (!deserializeJson(d, f))
    for (JsonObject o : d.as<JsonArray>()) {
      Link l;
      l.id = (const char*)(o["id"] | "");
      l.name = (const char*)(o["n"] | "");
      l.key = (const char*)(o["k"] | "");
      l.created = o["c"] | 0;
      l.expires = o["e"] | 0;
      if (l.id.length() && l.key.length() >= 12 && links.size() < MAX_LINKS) links.push_back(l);
    }
  f.close();
}

String match(const char* key) {
  if (!key || strlen(key) < 12) return "";
  Guard g;
  uint32_t t = now();
  for (auto& l : links)
    if (shantyman::sameSecret(key, l.key.c_str()) && live(l, t)) return l.id;
  return "";
}

bool exists(const String& id) {
  Guard g;
  uint32_t t = now();
  for (auto& l : links)
    if (l.id == id) return live(l, t);
  return false;
}

uint32_t expiresOf(const String& id) {
  Guard g;
  for (auto& l : links)
    if (l.id == id) return l.expires;
  return 0;
}

String add(const String& rawName, int days, String& err) {
  String name = rawName;
  name.trim();
  if (name.isEmpty() || name.length() > 40) return err = "Give the link a name (up to 40 characters).", "";
  if (days < 0 || days > 3660) return err = "Pick how long it lasts.", "";
  uint32_t t = now();
  if (days && !t) return err = "The radio doesn't know the date yet — try again in a minute.", "";
  Guard g;
  if (links.size() >= MAX_LINKS) return err = "That's the most saved links (20) — remove one first.", "";
  for (auto& l : links)
    if (l.name.equalsIgnoreCase(name)) return err = "There's already a link with that name.", "";
  Link l;
  l.id = randomText(8);
  l.name = name;
  l.key = randomText(16);
  l.created = t;
  l.expires = days ? t + (uint32_t)days * 86400 : 0;
  links.push_back(l);
  save();
  return l.id;
}

bool remove(const String& id) {
  Guard g;
  for (auto it = links.begin(); it != links.end(); ++it)
    if (it->id == id) {
      links.erase(it);
      save();
      return true;
    }
  return false;
}

void listJson(JsonArray out) {
  Guard g;
  uint32_t t = now();
  for (auto& l : links) {
    JsonObject o = out.add<JsonObject>();
    o["id"] = l.id;
    o["name"] = l.name;
    o["key"] = l.key;
    o["created"] = l.created;
    o["expires"] = l.expires;
    o["live"] = live(l, t);
  }
}

std::vector<String> pruneExpired(uint32_t t) {
  std::vector<String> gone;
  if (!t) return gone;
  Guard g;
  for (auto it = links.begin(); it != links.end();)
    if (!live(*it, t)) {
      gone.push_back(it->id);
      it = links.erase(it);
    } else {
      ++it;
    }
  if (!gone.empty()) save();
  return gone;
}

}  // namespace guestlinks
