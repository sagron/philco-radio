#include "ha_links.h"

#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>

#include <algorithm>
#include <mutex>

#include "app_state.h"
#include "fw_update.h"
#include "netlink.h"
#include "web.h"
#include "mem.h"

namespace halinks {

static String url, token;  // "http://homeassistant.local:8123"
static bool ok = false;
static String error;
static std::mutex mu;  // url, token, ok, error, active

// The last mood's devices to switch back off when it ends.
static std::vector<String> active;

enum class Kind : uint8_t { Set, List, Test };
struct Job {
  Kind kind;
  bool on;
  char entity[72];
};
static QueueHandle_t jobs;

static String domainOf(const String& id) { return id.substring(0, id.indexOf('.')); }

bool validEntity(const String& id) {
  int dot = id.indexOf('.');
  if (dot <= 0 || dot == (int)id.length() - 1 || id.length() > 70) return false;
  String d = id.substring(0, dot);
  if (d != "light" && d != "switch" && d != "scene") return false;
  for (size_t i = dot + 1; i < id.length(); i++) {
    char c = id[i];
    if (!(isdigit((unsigned char)c) || (c >= 'a' && c <= 'z') || c == '_')) return false;
  }
  return true;
}

// Home Assistant on the home network ("homeassistant.local", 192.168.x.x…) usually has no real
// certificate; anywhere else (Nabu Casa, your own domain) the certificate is checked.
static bool localHost(const String& host) {
  if (host.endsWith(".local") || host.indexOf('.') < 0) return true;
  IPAddress ip;
  if (!ip.fromString(host)) return false;
  return ip[0] == 10 || (ip[0] == 172 && ip[1] >= 16 && ip[1] < 32) || (ip[0] == 192 && ip[1] == 168) || ip[0] == 127 ||
         (ip[0] == 169 && ip[1] == 254);
}

static void setStatus(bool good, const String& why) {
  bool changed;
  {
    std::lock_guard<std::mutex> g(mu);
    changed = ok != good || error != why;
    ok = good;
    error = why;
  }
  if (changed) touchState(false);
}

// One request to Home Assistant; `body` empty for GET. Calls `read` with the response on 200.
static int request(const String& path, const String& body, std::function<void(HTTPClient&)> read = nullptr) {
  String u, t;
  {
    std::lock_guard<std::mutex> g(mu);
    u = url;
    t = token;
  }
  if (!u.length() || !t.length()) return -100;
  if (!netlink::up()) return -101;
  bool tls = u.startsWith("https://");
  String host = u.substring(tls ? 8 : 7);
  int end = host.indexOf('/');
  if (end >= 0) host = host.substring(0, end);
  int colon = host.lastIndexOf(':');
  if (colon > 0 && host.indexOf(']') < 0) host = host.substring(0, colon);
  WiFiClient plain;
  WiFiClientSecure secure;
  if (tls) {
    if (localHost(host)) secure.setInsecure();
    else secure.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  }
  HTTPClient http;
  http.setTimeout(8000);
  http.setConnectTimeout(5000);
  if (!http.begin(tls ? (WiFiClient&)secure : plain, u + path)) return -102;
  http.addHeader("Authorization", "Bearer " + t);
  http.addHeader("Content-Type", "application/json");
  int code = body.length() ? http.POST(body) : http.GET();
  if (code == 200 && read) read(http);
  http.end();
  return code;
}

static String explain(int code) {
  switch (code) {
    case -100: return "Set Home Assistant's address and a token first.";
    case -101: return "The radio isn't on the network.";
    case 401: return "Home Assistant refused the token. Make a new long-lived access token and save it again.";
    case 404: return "That address isn't Home Assistant (no /api there).";
  }
  if (code < 0) return "Couldn't reach Home Assistant at that address (" + HTTPClient::errorToString(code) + ").";
  return "Home Assistant answered " + String(code) + ".";
}

static void doSet(const String& id, bool on) {
  String d = domainOf(id);
  if (d == "scene" && !on) return;  // a scene has no off
  String body;
  JsonDocument b;
  b["entity_id"] = id;
  serializeJson(b, body);
  int code = request("/api/services/" + d + (on ? "/turn_on" : "/turn_off"), body);
  if (code == 200) setStatus(true, "");
  else {
    log_w("Home Assistant: %s %s: %d", id.c_str(), on ? "on" : "off", code);
    setStatus(false, code == 400 ? "Home Assistant has no " + id + " (renamed or removed?)." : explain(code));
  }
}

static void doList() {
  JsonDocument out;
  out["type"] = "haDevices";
  JsonArray list = out["devices"].to<JsonArray>();
  JsonDocument filter;
  filter[0]["entity_id"] = true;
  filter[0]["attributes"]["friendly_name"] = true;
  struct Dev { String id, name; };
  std::vector<Dev> found;
  int code = request("/api/states", "", [&](HTTPClient& http) {
    JsonDocument all;
    if (deserializeJson(all, http.getStream(), DeserializationOption::Filter(filter))) return;
    for (JsonObject e : all.as<JsonArray>()) {
      String id = e["entity_id"] | "";
      if (!validEntity(id)) continue;
      String name = e["attributes"]["friendly_name"] | "";
      found.push_back({id, name.length() ? name : id});
      if (found.size() >= 300) break;
    }
  });
  std::sort(found.begin(), found.end(), [](const Dev& a, const Dev& b) { return a.name.compareTo(b.name) < 0; });
  for (auto& d : found) {
    JsonObject o = list.add<JsonObject>();
    o["id"] = d.id;
    o["name"] = d.name;
  }
  out["ok"] = code == 200;
  if (code != 200) out["error"] = explain(code);
  setStatus(code == 200, code == 200 ? "" : explain(code));
  String js;
  serializeJson(out, js);
  web::broadcast(js);
}

static void task(void*) {
  Job j;
  for (;;) {
    if (xQueueReceive(jobs, &j, portMAX_DELAY) != pdTRUE) continue;
    switch (j.kind) {
      case Kind::Set: doSet(j.entity, j.on); break;
      case Kind::List: doList(); break;
      case Kind::Test: {
        int code = request("/api/", "");
        setStatus(code == 200, code == 200 ? "" : explain(code));
        break;
      }
    }
  }
}

static void post(Kind k, const String& entity = "", bool on = false) {
  if (!jobs) return;
  Job j{k, on, {}};
  strlcpy(j.entity, entity.c_str(), sizeof j.entity);
  if (xQueueSend(jobs, &j, 0) != pdTRUE) log_w("Home Assistant: too many requests waiting; dropped one");
}

void begin() {
  Preferences p;
  p.begin("halinks", true);
  url = p.getString("url", "");
  token = p.getString("token", "");
  p.end();
  jobs = xQueueCreate(24, sizeof(Job));
  mem::mustStart(jobs, "Home Assistant links (queue)");
  mem::mustStart(xTaskCreatePinnedToCore(task, "halinks", 12288, nullptr, 1, nullptr, 0) == pdPASS, "Home Assistant links (task)");
  if (url.length() && token.length()) post(Kind::Test);
}

static String cleanUrl(String u) {
  u.trim();
  while (u.endsWith("/")) u.remove(u.length() - 1);
  if (u.length() && !u.startsWith("http://") && !u.startsWith("https://")) u = "http://" + u;
  if (u.length() && u.indexOf(':', 8) < 0 && u.indexOf('/', 8) < 0 && u.startsWith("http://")) u += ":8123";  // HA's usual port
  return u.length() > 120 ? String() : u;
}

void configure(JsonVariantConst d) {
  {
    std::lock_guard<std::mutex> g(mu);
    if (d["clear"] | false) {
      url = "";
      token = "";
      ok = false;
      error = "";
      active.clear();
    } else {
      if (d["url"].is<const char*>()) url = cleanUrl(d["url"].as<const char*>());
      String t = d["token"] | "";
      t.trim();
      if (t.length() && t.length() < 400) token = t;
    }
    Preferences p;
    p.begin("halinks", false);
    p.putString("url", url);
    p.putString("token", token);
    p.end();
  }
  touchState(false);
  if (url.length() && token.length()) post(Kind::Test);
}

void addStatus(JsonObject o) {
  std::lock_guard<std::mutex> g(mu);
  o["url"] = url;
  o["token"] = token.length() > 0;
  o["ok"] = ok;
  if (error.length()) o["error"] = error;
}

void listDevices() { post(Kind::List); }
void test() { post(Kind::Test); }

static bool turnedOnBy(const std::vector<Link>& links, const String& id) {
  for (auto& l : links)
    if (l.on && l.id == id) return true;
  return false;
}

void moodStarted(const std::vector<Link>& links, bool offWhenEnds) {
  std::vector<String> off;
  {
    std::lock_guard<std::mutex> g(mu);
    for (auto& id : active)
      if (!turnedOnBy(links, id)) off.push_back(id);
    active.clear();
    if (offWhenEnds)
      for (auto& l : links)
        if (l.on && domainOf(l.id) != "scene") active.push_back(l.id);
  }
  for (auto& id : off) post(Kind::Set, id, false);
  for (auto& l : links) post(Kind::Set, l.id, l.on);
}

void moodEnded() {
  std::vector<String> off;
  {
    std::lock_guard<std::mutex> g(mu);
    off.swap(active);
  }
  for (auto& id : off) post(Kind::Set, id, false);
}

}  // namespace halinks
