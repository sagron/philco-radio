#include "stream_health.h"

#include <HTTPClient.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include <atomic>
#include <map>
#include <vector>

#include "app_state.h"
#include "config.h"
#include "extras.h"
#include "net_task.h"
#include "radio.h"
#include "local_stations.h"
#include "radio_browser.h"
#include "netlink.h"
#include "settings.h"

namespace streams {

struct Entry {
  Health health = Unknown;
  uint32_t checked = 0;  // epoch seconds
  String url;            // stream that last worked
};

static std::map<std::string, Entry> entries;
static uint32_t rev = 0;
static bool dirty = false;
static uint32_t dirtyAt = 0;

static Preferences prefs;
static bool autoOn = true;
static uint32_t lastRun = 0;  // epoch of the last full check
static bool requested = false;
static int requestedBand = -1;
static int runningBand = -1;  // band being checked, -1 = all
static constexpr uint32_t WEEK = 7 * 24 * 3600;

static uint32_t epoch() {
  time_t t = time(nullptr);
  return t < 1700000000 ? 0 : (uint32_t)t;
}

std::string key(const shantyman::Station& s) {
  if (s.preset > 0) return "";
  if (!s.rbUuid.empty()) return s.rbUuid;
  if (!s.rbName.empty()) return "name:" + s.rbName;
  return s.url;
}

// ---------------------------------------------------------------- storage

static void load() {
  JsonDocument doc;
  if (!settings::loadJson("/health.json", doc)) {
    for (JsonPair p : doc.as<JsonObject>()) {
      Entry e;
      e.health = (Health)(p.value()["s"] | 0);
      e.checked = p.value()["t"] | 0;
      e.url = (const char*)(p.value()["url"] | "");
      entries[p.key().c_str()] = e;
    }
  }
}

static void toJson(JsonObject o) {
  for (const auto& kv : entries) {
    JsonObject e = o[kv.first].to<JsonObject>();
    e["s"] = (int)kv.second.health;
    e["t"] = kv.second.checked;
    if (!kv.second.url.isEmpty()) e["url"] = kv.second.url;
  }
}

String json() {
  JsonDocument doc;
  toJson(doc.to<JsonObject>());
  String out;
  serializeJson(doc, out);
  return out;
}

static void changed() {
  rev++;
  dirty = true;
  dirtyAt = millis();
  touchState(false);
}

static void save() {
  // Forget stations that are no longer in the list.
  std::map<std::string, bool> live;
  for (const auto& s : radio::table().stations) live[key(s)] = true;
  for (const auto& s : radio::table().internet) live[key(s)] = true;
  for (const auto& s : local::table().stations) live[key(s)] = true;
  // Results for places picked recently are kept a month, so going back to one shows them at once.
  uint32_t e = epoch();
  for (auto it = entries.begin(); it != entries.end();)
    it = live.count(it->first) || (e && e - it->second.checked < 30 * 24 * 3600) ? std::next(it) : entries.erase(it);
  JsonDocument doc;
  toJson(doc.to<JsonObject>());
  settings::saveJson("/health.json", doc);
}

String lastGood(const std::string& k) {
  auto it = entries.find(k);
  return it == entries.end() || it->second.health != Ok ? String() : it->second.url;
}

void markResult(const std::string& k, bool ok, const String& url) {
  if (k.empty()) return;
  Entry& e = entries[k];
  Health h = ok ? Ok : Bad;
  bool diff = e.health != h || (ok && e.url != url);
  e.health = h;
  e.checked = epoch();
  if (ok) e.url = url;
  if (diff) changed();
}

// ---------------------------------------------------------------- weekly check

struct Probe {
  std::string key;
  String url, uuid, search;  // what to resolve
  Health result = Unknown;
  String working;
};
static std::vector<Probe>* job = nullptr;
static std::atomic<bool> running{false}, finished{false};
static size_t progress = 0;

// Fetch the start of a stream from the radio itself. Bad = server gone, HTTP error or a
// web page instead of audio. Unknown = couldn't tell (e.g. old SHOUTcast "ICY 200").
static Health probe(const String& url) {
  HTTPClient http;
  WiFiClientSecure tls;
  tls.setInsecure();  // only looking at headers, nothing is trusted from this
  WiFiClient plain;
  http.setTimeout(6000);
  http.setConnectTimeout(6000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  const char* hdrs[] = {"Content-Type"};
  http.collectHeaders(hdrs, 1);
  bool ok = url.startsWith("https:") ? http.begin(tls, url) : http.begin(plain, url);
  if (!ok) return Bad;
  int code = http.GET();
  Health h;
  if (code == HTTPC_ERROR_CONNECTION_REFUSED || code == HTTPC_ERROR_NOT_CONNECTED) h = Bad;
  else if (code >= 400) h = Bad;
  else if (code >= 200 && code < 300) h = shantyman::isStreamContentType(http.header("Content-Type").c_str()) ? Ok : Bad;
  else h = Unknown;
  http.end();
  return h;
}

static void taskWork() {
  for (size_t i = 0; i < job->size(); i++) {
    Probe& p = (*job)[i];
    progress = i;
    String cands[5];
    int n = 0;
    if (!p.url.isEmpty()) cands[n++] = p.url;
    if (!p.uuid.isEmpty()) {
      String u, name;
      bool healthy;
      if (radiobrowser::resolve(p.uuid, u, name, healthy)) cands[n++] = u;
    }
    if (n == 0 && !p.search.isEmpty()) n += radiobrowser::search(p.search, cands + n, 2);
    p.result = n ? Bad : Unknown;  // nothing to try: unknown (offline directory?)
    for (int c = 0; c < n; c++) {
      Health h = probe(cands[c]);
      if (h == Ok) {
        p.result = Ok;
        p.working = cands[c];
        break;
      }
      if (h == Unknown) p.result = Unknown;
    }
    vTaskDelay(pdMS_TO_TICKS(200));
  }
  finished = true;
}
static void task(void*) {
  taskWork();
  vTaskDelete(nullptr);  // the work's locals are gone by now: a task that deletes itself never runs its own destructors
}

// The stations to check (each stream once).
static void fillProbes(int band) {
  std::map<std::string, bool> seen;
  std::vector<const shantyman::Station*> pick;
  for (const auto& s : radio::table().stations)
    if (band < 0 || static_cast<int>(s.band) == band) pick.push_back(&s);
  for (const auto& s : radio::table().internet)
    if (band < 0 || band == INTERNET) pick.push_back(&s);
  for (const auto& s : local::table().stations)
    if (band < 0 || band == LOCAL) pick.push_back(&s);
  for (const shantyman::Station* sp : pick) {
    const auto& s = *sp;
    std::string k = key(s);
    if (k.empty() || seen[k]) continue;
    seen[k] = true;
    Probe p;
    p.key = k;
    p.url = s.url.c_str();
    p.uuid = s.rbUuid.c_str();
    p.search = (s.rbName.empty() ? s.name : s.rbName).c_str();
    job->push_back(p);
  }
}

static void start(int band) {
  runningBand = band;
  job = new (std::nothrow) std::vector<Probe>();
  if (!job) return;  // no memory just now: the next check tries again
  try {
    fillProbes(band);
  } catch (const std::bad_alloc&) {
    log_e("streams: out of memory listing the stations to check");
    job->clear();
  }
  if (job->empty()) {
    delete job;
    job = nullptr;
    if (band < 0) {
      lastRun = epoch();
      prefs.putUInt("last", lastRun);
    }
    return;
  }
  progress = 0;
  finished = false;
  running = true;
  if (xTaskCreatePinnedToCore(task, "streams", 8192, nullptr, 1, nullptr, 0) != pdPASS) {
    delete job;
    job = nullptr;
    running = false;
  }
  touchState(false);
}

static void finish() {
  running = false;
  // Results only count if the internet was up: otherwise everything would look dead.
  if (net::internetOk()) {
    uint32_t e = epoch();
    for (auto& p : *job) {
      if (p.result == Unknown) continue;
      Entry& en = entries[p.key];
      en.health = p.result;
      en.checked = e;
      if (p.result == Ok && en.url.isEmpty()) en.url = p.working;
    }
    if (runningBand < 0) {  // the weekly schedule counts full checks only
      lastRun = e;
      prefs.putUInt("last", lastRun);
    }
    changed();
  }
  delete job;
  job = nullptr;
  touchState(false);
}

void begin() {
  prefs.begin("streams", false);
  autoOn = prefs.getBool("auto", true);
  lastRun = prefs.getUInt("last", 0);
  load();
}

void checkNow(int band) {
  requested = true;
  requestedBand = band;
}

void setAuto(bool on) {
  autoOn = on;
  prefs.putBool("auto", on);
  touchState(false);
}

void loop(uint32_t now) {
  if (finished.exchange(false)) finish();
  if (dirty && now - dirtyAt > 5000) {  // batch writes
    dirty = false;
    save();
  }
  static uint32_t lastEval = 0;
  if (running || (!requested && now - lastEval < 60000)) return;
  lastEval = now;
  uint32_t e = epoch();
  if (!e || !netlink::up() || !net::internetOk()) return;
  if (requested) {
    requested = false;
    start(requestedBand);
    return;
  }
  // Weekly, while the radio is off (it's several requests per station).
  if (autoOn && !state.power && e - lastRun >= WEEK) start(-1);
}

uint32_t revision() { return rev; }

void addStatus(JsonObject o) {
  o["auto"] = autoOn;
  o["running"] = running.load();
  o["progress"] = running ? (int)progress : 0;
  o["total"] = running && job ? (int)job->size() : 0;
  if (running && runningBand == INTERNET) o["band"] = "INTERNET";
  else if (running && runningBand == LOCAL) o["band"] = "LOCAL";
  else if (running && runningBand >= 0) o["band"] = shantyman::bandInfo(static_cast<shantyman::Band>(runningBand)).name;
  o["checked"] = lastRun;
  int bad = 0;
  for (const auto* list : {&radio::table().stations, &radio::table().internet})
    for (const auto& s : *list) {
      auto it = entries.find(key(s));
      if (it != entries.end() && it->second.health == Bad) bad++;
    }
  o["bad"] = bad;
  o["rev"] = rev;
}

}  // namespace streams
