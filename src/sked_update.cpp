#include "sked_update.h"

#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <time.h>

#include <atomic>
#include <memory>
#include <new>

#include "app_state.h"
#include "bands.h"
#include "config.h"
#include "eibi.h"
#include "radio.h"
#include "station_table.h"
#include "netlink.h"
#include "mem.h"

using shantyman::EibiCollector;
using shantyman::EibiKey;

namespace sked {

static constexpr uint32_t DAY = 24 * 3600;
static constexpr uint32_t RETRY_AFTER = 3 * 3600;  // after a failed download
static constexpr size_t MIN_VALID_LINES = 1000;    // a real season file has ~10,000+

static Preferences prefs;
static bool autoOn = true;
static uint32_t lastCheck = 0;   // epoch of the last successful check
static uint32_t retryAt = 0;     // epoch; 0 = none pending
static String lastMod, season, status = "Not checked yet";
static bool requested = false;
static uint32_t lastEval = 0;

// Download task -> main loop
struct Job {
  String season, url, ifModifiedSince;
  std::unique_ptr<EibiCollector> col;
  int httpCode = 0;
  String lastMod, error;
};
static Job* job = nullptr;            // owned by the task while running
static std::atomic<bool> running{false}, finished{false};

static uint32_t epoch() {
  time_t t = time(nullptr);
  return t < 1700000000 ? 0 : (uint32_t)t;
}

static void save() {
  prefs.putBool("auto", autoOn);
  prefs.putUInt("last", lastCheck);
  prefs.putString("lm", lastMod);
  prefs.putString("season", season);
  prefs.putString("msg", status);
}

void begin() {
  prefs.begin("sked", false);
  autoOn = prefs.getBool("auto", true);
  lastCheck = prefs.getUInt("last", 0);
  lastMod = prefs.getString("lm", "");
  season = prefs.getString("season", "");
  status = prefs.getString("msg", status);
}

void updateNow() { requested = true; lastEval = 0; }

void setAuto(bool on) {
  autoOn = on;
  save();
  touchState(false);
}

void addStatus(JsonObject o) {
  o["auto"] = autoOn;
  o["season"] = season;
  o["checked"] = lastCheck;  // epoch seconds, 0 = never
  o["status"] = status;
  o["running"] = running.load();
}

// Unique (eibi, lang) pairs in stations.json.
static std::vector<EibiKey> currentKeys() {
  std::vector<EibiKey> keys;
  JsonDocument doc;
  if (deserializeJson(doc, radio::stationsJson())) return keys;
  for (JsonObject o : doc["stations"].as<JsonArray>()) {
    std::string name = (const char*)(o["eibi"] | ""), lang = (const char*)(o["lang"] | "");
    if (name.empty()) continue;
    bool seen = false;
    for (const auto& k : keys) seen |= k.station == name && k.lang == lang;
    if (!seen) keys.push_back({name, lang});
  }
  return keys;
}

static void taskWork() {
  Job& j = *job;
  HTTPClient http;
  http.useHTTP10(true);  // no chunked encoding, so the body is plain lines
  http.setTimeout(20000);
  http.setUserAgent("ShantymanRadio/1.0 (ESP32)");
  const char* hdrs[] = {"Last-Modified"};
  http.collectHeaders(hdrs, 1);
  if (http.begin(j.url)) {
    if (j.ifModifiedSince.length()) http.addHeader("If-Modified-Since", j.ifModifiedSince);
    j.httpCode = http.GET();
    if (j.httpCode == 200) {
      j.lastMod = http.header("Last-Modified");
      WiFiClient* st = http.getStreamPtr();
      int remaining = http.getSize();  // -1 if unknown
      std::string line;
      Scratch buf(512);
      if (!buf.ok()) j.error = "out of memory";
      uint32_t lastData = millis(), began = millis();
      size_t got = 0;
      try {
      while (buf.ok() && (http.connected() || st->available())) {
        if (millis() - began > 10 * 60 * 1000UL || got > 16 * 1024 * 1024) {  // the real file is ~1 MB
          j.error = "download too long";
          break;
        }
        int n = st->available();
        if (n <= 0) {
          if (millis() - lastData > 20000) {
            j.error = "download stalled";
            break;
          }
          delay(5);
          continue;
        }
        n = st->read(buf.data(), n < (int)buf.size() ? n : (int)buf.size());
        if (n <= 0) continue;
        lastData = millis();
        got += n;
        for (int i = 0; i < n; i++) {
          char c = buf.chars()[i];
          if (c == '\n') {
            j.col->feed(line);
            line.clear();
          } else if (line.size() < 400) {
            line += c;
          }
        }
        if (remaining > 0 && (remaining -= n) <= 0) break;
      }
      if (!line.empty()) j.col->feed(line);
      } catch (const std::bad_alloc&) {  // the schedule outgrew the memory left: keep the old one
        j.error = "out of memory";
      }
    }
    http.end();
  } else {
    j.error = "bad URL";
  }
  finished = true;
}
static void task(void*) {
  taskWork();
  vTaskDelete(nullptr);  // the work's locals are gone by now: a task that deletes itself never runs its own destructors
}

static void start(uint32_t nowEpoch) {
  auto keys = currentKeys();
  if (keys.empty()) {
    status = "No imported shortwave broadcasters to update";
    lastCheck = nowEpoch;
    save();
    touchState(false);
    return;
  }
  time_t t = nowEpoch;
  struct tm g;
  gmtime_r(&t, &g);
  job = new (std::nothrow) Job();
  if (job) {
    job->season = shantyman::eibiSeason(g.tm_year + 1900, g.tm_mon + 1, g.tm_mday).c_str();
    job->url = String(EIBI_BASE_URL) + shantyman::eibiFileName(job->season.c_str()).c_str();
    // Only ask "changed since?" for the same season's file; a new season always downloads.
    if (job->season == season) job->ifModifiedSince = lastMod;
    const auto& sw = shantyman::bandInfo(shantyman::Band::SW);
    job->col.reset(new (std::nothrow) EibiCollector(std::move(keys), sw.minKhz, sw.maxKhz, job->season.c_str()));
  }
  if (!job || !job->col) {
    delete job;
    job = nullptr;
    status = "The radio is short of memory just now: the schedule check didn't start";
    touchState(false);
    return;
  }
  finished = false;
  running = true;
  status = "Checking " + job->season + "…";
  touchState(false);
  if (xTaskCreatePinnedToCore(task, "sked", 10240, nullptr, 1, nullptr, 0) != pdPASS) {
    delete job;
    job = nullptr;
    running = false;
    status = "Could not start the update";
    retryAt = nowEpoch + RETRY_AFTER;
    touchState(false);
  }
}

// Rebuild stations.json with the new slots. Returns the number of broadcasters changed.
static int apply(const EibiCollector& col, int& stale) {
  JsonDocument doc;
  String before = radio::stationsJson();
  if (deserializeJson(doc, before)) return -1;
  JsonDocument out;
  for (JsonPair kv : doc.as<JsonObject>())  // keep everything else (the Internet tab, …)
    if (strcmp(kv.key().c_str(), "stations")) out[kv.key()] = kv.value();
  JsonArray arr = out["stations"].to<JsonArray>();
  std::vector<JsonObject> templ(col.keys().size());
  auto keyOf = [&](JsonObject o) -> int {
    const char* e = o["eibi"] | "";
    if (!*e) return -1;
    const char* l = o["lang"] | "";
    for (size_t k = 0; k < col.keys().size(); k++)
      if (col.keys()[k].station == e && col.keys()[k].lang == l) return (int)k;
    return -1;
  };
  std::vector<bool> staleKey(col.keys().size(), false);
  for (JsonObject o : doc["stations"].as<JsonArray>()) {
    int k = keyOf(o);
    if (k >= 0 && !col.rows(k).empty()) {
      if (templ[k].isNull()) templ[k] = o;
      continue;  // replaced below
    }
    JsonObject n = arr.add<JsonObject>();
    n.set(o);
    if (k >= 0) {
      n["stale"] = true;
      staleKey[k] = true;
    }
  }
  int changedKeys = 0;
  for (size_t k = 0; k < col.keys().size(); k++) {
    if (templ[k].isNull()) continue;
    for (const auto& r : col.rows(k)) {
      JsonObject n = arr.add<JsonObject>();
      n["band"] = "SW";
      n["khz"] = r.khz;
      for (const char* f : {"name", "rb", "rbName", "url", "preset"})
        if (!templ[k][f].isNull()) n[f] = templ[k][f];
      n["eibi"] = col.keys()[k].station;
      n["lang"] = col.keys()[k].lang;
      JsonObject w = n["windows"].to<JsonArray>().add<JsonObject>();
      w["from"] = shantyman::formatHHMM(r.startMin);
      w["to"] = shantyman::formatHHMM(r.endMin);
      if (!r.days.empty()) w["days"] = r.days;
      if (r.dateFrom != shantyman::NO_DAY) w["dateFrom"] = shantyman::formatIsoDate(r.dateFrom);
      if (r.dateTo != shantyman::NO_DAY) w["dateTo"] = shantyman::formatIsoDate(r.dateTo);
    }
  }
  stale = 0;
  for (bool s : staleKey) stale += s;
  String after;
  serializeJson(out, after);
  if (after == before) return 0;
  // Count broadcasters whose slots actually differ (for the status line).
  JsonDocument a;
  deserializeJson(a, after);
  for (size_t k = 0; k < col.keys().size(); k++) {
    String x, y;
    for (JsonObject o : doc["stations"].as<JsonArray>())
      if (keyOf(o) == (int)k) x += String((uint32_t)(o["khz"] | 0)) + (const char*)(o["windows"][0]["from"] | "") + (const char*)(o["windows"][0]["to"] | "") + (const char*)(o["windows"][0]["days"] | "") + (const char*)(o["windows"][0]["dateFrom"] | "") + (const char*)(o["windows"][0]["dateTo"] | "") + ";";
    for (JsonObject o : a["stations"].as<JsonArray>())
      if (keyOf(o) == (int)k) y += String((uint32_t)(o["khz"] | 0)) + (const char*)(o["windows"][0]["from"] | "") + (const char*)(o["windows"][0]["to"] | "") + (const char*)(o["windows"][0]["days"] | "") + (const char*)(o["windows"][0]["dateFrom"] | "") + (const char*)(o["windows"][0]["dateTo"] | "") + ";";
    if (x != y) changedKeys++;
  }
  if (!radio::saveStations(after)) return -1;
  return changedKeys;
}

static void finish(uint32_t nowEpoch) {
  Job* j = job;
  job = nullptr;
  running = false;
  if (j->httpCode == 304) {
    status = "Schedule " + j->season + " unchanged";
    lastCheck = nowEpoch;
    retryAt = 0;
  } else if (j->httpCode == 200 && j->error.isEmpty() && j->col->validLines() >= MIN_VALID_LINES) {
    int stale = 0;
    int changed = apply(*j->col, stale);
    if (changed < 0) {
      status = "Downloaded " + j->season + " but could not save stations";
      retryAt = nowEpoch + RETRY_AFTER;
    } else {
      season = j->season;
      lastMod = j->lastMod;
      lastCheck = nowEpoch;
      retryAt = 0;
      status = "Schedule " + season + ": ";
      status += changed ? String(changed) + " broadcaster" + (changed == 1 ? "" : "s") + " updated" : String("no changes");
      if (stale) status += ", " + String(stale) + " no longer listed";
    }
  } else {
    if (j->httpCode == 404) status = "Schedule " + j->season + " not published yet";
    else if (j->httpCode == 200) status = "Download incomplete" + (j->error.length() ? " (" + j->error + ")" : String(""));
    else status = "Download failed (" + (j->httpCode < 0 ? HTTPClient::errorToString(j->httpCode) : String(j->httpCode)) + ")";
    retryAt = nowEpoch + RETRY_AFTER;
  }
  log_i("EiBi update: %s", status.c_str());
  delete j;
  save();
  touchState(false);
}

void loop(uint32_t now) {
  if (finished.exchange(false)) finish(epoch());
  if (running) return;
  if (!requested && now - lastEval < 60000 && lastEval) return;
  lastEval = now;
  uint32_t e = epoch();
  if (!e || !netlink::up()) return;
  if (requested) {
    requested = false;
    start(e);
    return;
  }
  if (!autoOn) return;
  if (retryAt && e < retryAt) return;
  uint32_t since = e - lastCheck;
  // Due once a day; wait for the radio to be switched off, unless it's been on for 2 days.
  if (since >= DAY && (!state.power || since >= 2 * DAY)) start(e);
}

}  // namespace sked
