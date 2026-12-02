#include "guest_links.h"

#include <LittleFS.h>
#include <esp_random.h>
#include <time.h>

#include "app_state.h"
#include "hub_logic.h"

#include <esp_timer.h>

namespace guestlinks {

struct Link {
  String id, name, key;
  uint32_t created = 0, expires = 0;  // epoch seconds; expires 0 = never
};

static std::vector<Link> links;

struct Code {
  String id, key, by;
  uint32_t issued = 0;    // epoch seconds; 0 = before the clock, see up
  uint32_t up = 0;        // seconds since start-up when issued (only while issued is 0)
};
static std::vector<Code> codes;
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

static uint32_t upSecs() { return (uint32_t)(esp_timer_get_time() / 1000000ULL); }
static uint32_t lifetime() { return (uint32_t)state.guestHours * 3600; }  // 0: no end
static uint32_t codeExpires(const Code& c) { return c.issued && lifetime() ? c.issued + lifetime() : 0; }
static bool live(const Code& c, uint32_t t) {
  if (!lifetime()) return true;  // permanent (set by an admin)
  if (c.issued) return !t || c.issued + lifetime() > t;  // no clock after a restart: keep until it's back
  return c.up + lifetime() > upSecs();
}
// Once the clock is known, codes made before it get their real issue time.
static bool dateCodes(uint32_t t) {
  if (!t) return false;
  bool any = false;
  uint32_t u = upSecs();
  for (auto& c : codes)
    if (!c.issued) c.issued = t - (u - c.up), any = true;
  return any;
}

static void saveCodes() {  // caller holds the lock; only dated codes outlast a restart
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  for (auto& c : codes) {
    if (!c.issued) continue;
    JsonObject o = a.add<JsonObject>();
    o["id"] = c.id;
    o["k"] = c.key;
    o["b"] = c.by;
    o["i"] = c.issued;
  }
  File f = LittleFS.open("/guestcodes.json.tmp", "w");
  if (!f) return;
  serializeJson(d, f);
  f.close();
  LittleFS.rename("/guestcodes.json.tmp", "/guestcodes.json");
}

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
  codes.clear();
  if (File c = LittleFS.open("/guestcodes.json", "r")) {
    JsonDocument d;
    if (!deserializeJson(d, c))
      for (JsonObject o : d.as<JsonArray>()) {
        Code x;
        x.id = (const char*)(o["id"] | "");
        x.key = (const char*)(o["k"] | "");
        x.by = (const char*)(o["b"] | "");
        x.issued = o["i"] | 0;
        if (x.id.startsWith("c:") && x.key.length() >= 12 && x.issued && codes.size() < MAX_CODES) codes.push_back(x);
      }
    c.close();
  }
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
  for (auto& c : codes)
    if (shantyman::sameSecret(key, c.key.c_str()) && live(c, t)) return c.id;
  return "";
}

bool exists(const String& id) {
  Guard g;
  uint32_t t = now();
  for (auto& l : links)
    if (l.id == id) return live(l, t);
  for (auto& c : codes)
    if (c.id == id) return live(c, t);
  return false;
}

uint32_t expiresOf(const String& id) {
  Guard g;
  for (auto& l : links)
    if (l.id == id) return l.expires;
  for (auto& c : codes)
    if (c.id == id) return codeExpires(c);
  return 0;
}

Issued issueCode(const String& by) {
  Guard g;
  uint32_t t = now();
  dateCodes(t);
  // Permanent codes: the QR stays the same (the newest code is reused), like a printed card.
  if (!lifetime() && !codes.empty()) return {codes.back().id, codes.back().key, 0};
  while (codes.size() >= MAX_CODES) codes.erase(codes.begin());  // the oldest goes (its guests keep their sign-in until it would have run out)
  Code c;
  c.id = "c:" + randomText(8);
  c.key = randomText(14);
  c.by = by.substring(0, 40);
  c.issued = t;
  c.up = t ? 0 : upSecs();
  codes.push_back(c);
  saveCodes();
  return {c.id, c.key, codeExpires(c)};
}

std::vector<String> clearCodes() {
  Guard g;
  std::vector<String> ids;
  for (auto& c : codes) ids.push_back(c.id);
  codes.clear();
  saveCodes();
  return ids;
}

void codesJson(JsonArray out) {
  Guard g;
  uint32_t t = now(), u = upSecs();
  for (auto& c : codes) {
    if (!live(c, t)) continue;
    JsonObject o = out.add<JsonObject>();
    o["id"] = c.id;
    o["by"] = c.by;
    if (!lifetime()) {
      if (c.issued) o["issued"] = c.issued;
      o["never"] = true;
    } else if (c.issued) {
      o["issued"] = c.issued;
      o["expires"] = codeExpires(c);
    } else {
      o["left"] = c.up + lifetime() - u;  // seconds, when the date isn't known yet
    }
  }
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
  for (auto it = codes.begin(); it != codes.end(); ++it)
    if (it->id == id) {
      codes.erase(it);
      saveCodes();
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
  Guard g;
  bool dated = dateCodes(t);
  size_t before = codes.size();
  for (auto it = codes.begin(); it != codes.end();)  // works without the clock too (start-up time)
    if (!live(*it, t)) {
      gone.push_back(it->id);
      it = codes.erase(it);
    } else {
      ++it;
    }
  if (dated || codes.size() != before) saveCodes();
  if (!t) return gone;
  size_t codesGone = gone.size();
  for (auto it = links.begin(); it != links.end();)
    if (!live(*it, t)) {
      gone.push_back(it->id);
      it = links.erase(it);
    } else {
      ++it;
    }
  if (gone.size() > codesGone) save();
  return gone;
}

}  // namespace guestlinks
