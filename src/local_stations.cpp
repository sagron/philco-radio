#include "local_stations.h"

#include <HTTPClient.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include <atomic>

#include "app_state.h"
#include "config.h"
#include "local_fcc.h"

namespace local {

static constexpr uint32_t MONTH = 30 * 24 * 3600;
static constexpr uint32_t RETRY_AFTER = 6 * 3600;
static constexpr size_t MAX_RECORDS = 1500;

static Preferences prefs;
static bool autoOn = true;
static String zip, place, status = "Set your ZIP code to find local stations";
static double lat = 0, lon = 0;
static uint32_t updated = 0, retryAt = 0, rev = 0;
static bool requested = false;
static philco::StationTable stations;

struct Job {
  String zip, place, error;
  double lat = 0, lon = 0;
  bool needGeocode = false;
  std::vector<philco::FccRecord> recs;
  int fm = 0, am = 0;
};
static Job* job = nullptr;
static std::atomic<bool> running{false}, finished{false};

static uint32_t epoch() {
  time_t t = time(nullptr);
  return t < 1700000000 ? 0 : (uint32_t)t;
}

static void savePrefs() {
  prefs.putBool("auto", autoOn);
  prefs.putString("zip", zip);
  prefs.putString("place", place);
  prefs.putDouble("lat", lat);
  prefs.putDouble("lon", lon);
  prefs.putUInt("upd", updated);
  prefs.putString("msg", status);
}

static void loadTable() {
  stations.stations.clear();
  File f = LittleFS.open("/local.json", "r");
  if (!f) return;
  JsonDocument doc;
  if (!deserializeJson(doc, f)) {
    for (JsonObject o : doc["stations"].as<JsonArray>()) {
      philco::Station s;
      if (!philco::bandFromName(o["band"] | "", s.band)) continue;
      s.khz = o["khz"] | 0;
      JsonObject p = o["picks"][0];
      if (p.isNull()) continue;
      const char* call = p["call"] | "";
      String name = call;
      const char* city = p["city"] | "";
      if (*city) name += String(" · ") + city + ", " + (const char*)(p["st"] | "");
      s.name = name.c_str();
      s.rbName = call;  // Radio Browser search by call sign
      stations.stations.push_back(s);
    }
  }
  f.close();
}

// Title-case "NEW LONDON" -> "New London".
static String titleCase(const std::string& s) {
  String o;
  bool start = true;
  for (char c : s) {
    o += start ? (char)toupper((unsigned char)c) : (char)tolower((unsigned char)c);
    start = c == ' ' || c == '-' || c == '.';
  }
  return o;
}

static bool getText(const String& url, String& body) {
  WiFiClientSecure tls;
  tls.setInsecure();  // public, read-only data
  HTTPClient http;
  http.setTimeout(15000);
  http.setUserAgent("PhilcoRadio/" FW_VERSION);
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  if (code == 200) body = http.getString();
  http.end();
  return code == 200;
}

// Stream the FCC text output line by line into j.recs.
static bool fetchFcc(Job& j, const char* base, int km, int& count) {
  int ld, lm, ls, od, om, os;
  philco::toDms(j.lat, ld, lm, ls);
  philco::toDms(j.lon, od, om, os);
  String url = String(base) + "&NS=" + (j.lat >= 0 ? "N" : "S") + "&dlat2=" + ld + "&mlat2=" + lm + "&slat2=" + ls +
               "&EW=" + (j.lon < 0 ? "W" : "E") + "&dlon2=" + od + "&mlon2=" + om + "&slon2=" + os + "&radius=" + km;
  WiFiClientSecure tls;
  tls.setInsecure();
  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(20000);
  http.setUserAgent("PhilcoRadio/" FW_VERSION);
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  if (code != 200) {
    j.error = "FCC query failed (" + String(code) + ")";
    http.end();
    return false;
  }
  WiFiClient* st = http.getStreamPtr();
  std::string line;
  uint8_t buf[512];
  uint32_t lastData = millis();
  while (http.connected() || st->available()) {
    int n = st->available();
    if (n <= 0) {
      if (millis() - lastData > 20000) break;
      delay(5);
      continue;
    }
    n = st->read(buf, n < (int)sizeof buf ? n : (int)sizeof buf);
    if (n <= 0) continue;
    lastData = millis();
    for (int i = 0; i < n; i++) {
      char c = (char)buf[i];
      if (c == '\n') {
        philco::FccRecord r;
        if (j.recs.size() < MAX_RECORDS && philco::parseFccLine(line, r)) {
          j.recs.push_back(r);
          count++;
        }
        line.clear();
      } else if (line.size() < 600) {
        line += c;
      }
    }
  }
  http.end();
  return true;
}

static void task(void*) {
  Job& j = *job;
  if (j.needGeocode) {
    String body;
    if (getText(String(ZIP_GEOCODE_URL) + j.zip, body)) {
      JsonDocument d;
      if (!deserializeJson(d, body)) {
        JsonObject p = d["places"][0];
        j.lat = atof(p["latitude"] | "0");
        j.lon = atof(p["longitude"] | "0");
        j.place = String((const char*)(p["place name"] | "")) + ", " + (const char*)(p["state abbreviation"] | "");
      }
    }
    if (j.lat == 0 && j.lon == 0) j.error = "ZIP code " + j.zip + " not found";
  }
  if (j.error.isEmpty()) {
    bool ok = fetchFcc(j, FCC_FM_QUERY, LOCAL_FM_KM, j.fm);
    ok = fetchFcc(j, FCC_AM_QUERY, LOCAL_AM_KM, j.am) && ok;
    if (ok && j.recs.empty()) j.error = "The FCC lists no stations near " + j.zip;
  }
  finished = true;
  vTaskDelete(nullptr);
}

static void start() {
  if (zip.isEmpty()) return;
  job = new Job();
  job->zip = zip;
  job->needGeocode = lat == 0 && lon == 0;
  job->lat = lat;
  job->lon = lon;
  job->place = place;
  job->recs.reserve(400);
  finished = false;
  running = true;
  status = "Looking up stations near " + zip + "…";
  touchState(false);
  if (xTaskCreatePinnedToCore(task, "local", 10240, nullptr, 1, nullptr, 0) != pdPASS) {
    delete job;
    job = nullptr;
    running = false;
    status = "Could not start the lookup";
    touchState(false);
  }
}

static void finish() {
  Job* j = job;
  job = nullptr;
  running = false;
  uint32_t e = epoch();
  if (j->zip != zip) {  // ZIP changed while we were busy: start over
    delete j;
    requested = true;
    return;
  }
  if (!j->error.isEmpty()) {
    status = j->error;
    retryAt = e + RETRY_AFTER;
  } else {
    lat = j->lat;
    lon = j->lon;
    place = j->place;
    auto groups = philco::pickLocal(j->recs, lat, lon, LOCAL_FM_KM, LOCAL_AM_KM);
    JsonDocument doc;
    doc["zip"] = zip;
    doc["place"] = place;
    doc["updated"] = e;
    JsonArray arr = doc["stations"].to<JsonArray>();
    for (const auto& g : groups) {
      JsonObject o = arr.add<JsonObject>();
      o["band"] = philco::bandInfo(g.band).name;
      o["khz"] = g.khz;
      JsonArray picks = o["picks"].to<JsonArray>();
      for (const auto& p : g.picks) {
        JsonObject q = picks.add<JsonObject>();
        q["call"] = p.call;
        q["city"] = titleCase(p.city);
        q["st"] = p.state;
        q["km"] = (int)lroundf(p.km);
        q["kw"] = p.kw;
        if (p.service != "FM" && p.service != "AM" && !p.service.empty()) q["svc"] = p.service;
        if (p.daytimeOnly) q["day"] = true;
      }
    }
    File f = LittleFS.open("/local.json", "w");
    if (f) {
      serializeJson(doc, f);
      f.close();
    }
    loadTable();
    updated = e;
    retryAt = 0;
    rev++;
    status = String(groups.size()) + " frequencies with local stations near " + place;
    log_i("Local stations: %u frequencies (%d FM, %d AM records)", (unsigned)groups.size(), j->fm, j->am);
  }
  delete j;
  savePrefs();
  touchState(false);
}

void begin() {
  prefs.begin("local", false);
  autoOn = prefs.getBool("auto", true);
  zip = prefs.getString("zip", state.zip);
  place = prefs.getString("place", "");
  lat = prefs.getDouble("lat", 0);
  lon = prefs.getDouble("lon", 0);
  updated = prefs.getUInt("upd", 0);
  status = prefs.getString("msg", status);
  loadTable();
}

void setZip(const String& z) {
  if (z == zip) return;
  zip = z;
  lat = lon = 0;  // geocode the new one
  place = "";
  stations.stations.clear();
  LittleFS.remove("/local.json");
  rev++;
  savePrefs();
  requested = !zip.isEmpty();
  if (zip.isEmpty()) status = "Set your ZIP code to find local stations";
  touchState(false);
}

void updateNow() { requested = true; }

void setAuto(bool on) {
  autoOn = on;
  savePrefs();
  touchState(false);
}

bool enabled() { return autoOn; }
const philco::StationTable& table() { return stations; }
uint32_t revision() { return rev; }

String json() {
  File f = LittleFS.open("/local.json", "r");
  if (!f) return "{\"stations\":[]}";
  String s = f.readString();
  f.close();
  return s;
}

void addStatus(JsonObject o) {
  o["auto"] = autoOn;
  o["zip"] = zip;
  o["place"] = place;
  o["updated"] = updated;
  o["count"] = (int)stations.stations.size();
  o["running"] = running.load();
  o["status"] = status;
  o["rev"] = rev;
}

void loop(uint32_t now) {
  if (finished.exchange(false)) finish();
  if (running) return;
  static uint32_t lastEval = 0;
  if (!requested && lastEval && now - lastEval < 60000) return;
  lastEval = now;
  uint32_t e = epoch();
  if (!e || WiFi.status() != WL_CONNECTED || zip.isEmpty()) return;
  if (requested) {
    requested = false;
    start();
    return;
  }
  if (retryAt && e < retryAt) return;
  if (e - updated >= MONTH && !state.power) start();  // monthly, while the radio is off
}

}  // namespace local
