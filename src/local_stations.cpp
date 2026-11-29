#include "local_stations.h"

#include <HTTPClient.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include <mbedtls/sha256.h>

#include <algorithm>
#include <atomic>

#include "app_state.h"
#include "checksum.h"
#include "config.h"
#include "fw_update.h"
#include "local_fcc.h"
#include "location.h"

namespace local {

static constexpr uint32_t MONTH = 30 * 24 * 3600;
static constexpr uint32_t RETRY_AFTER = 6 * 3600;
static constexpr size_t MAX_RECORDS = 1500;
static constexpr uint32_t WEEK = 7 * 24 * 3600;

// Where the radio is. Automatic: estimated from the internet connection on first start and
// re-checked weekly (a move of more than 30 km redoes the search). Fixed: a ZIP code,
// coordinates typed in, or the phone's location ("Use my location"); never changed by itself.
enum class Mode : uint8_t { Auto, Fixed };
static Mode mode = Mode::Auto;
static String source = "internet";  // internet | zip | coords | phone

static Preferences prefs;
static bool autoOn = true;
static String zip, place, status = "Finding where the radio is…";
static String country;     // ISO code, "" until known; "US" uses the FCC, anything else a list
static String listSource;  // credit for the list the stations came from
static double lat = 0, lon = 0;
static uint32_t updated = 0, retryAt = 0, rev = 0, ipChecked = 0, gen = 0;
static bool requested = false;
static philco::StationTable stations;

struct Job {
  String zip, place, error, country, listSource;
  double lat = 0, lon = 0;
  bool needIp = false, ipOnly = false, needGeocode = false, needReverse = false;
  uint32_t gen = 0;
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
  prefs.putUChar("mode", (uint8_t)mode);
  prefs.putString("src", source);
  prefs.putUInt("ipChk", ipChecked);
  prefs.putString("zip", zip);
  prefs.putString("cc", country);
  prefs.putString("lsrc", listSource);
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
      const char* given = p["name"] | "";
      String name = *given ? given : call;
      const char* city = p["city"] | "";
      if (*city) name += String(" · ") + city + ", " + (const char*)(p["st"] | "");
      s.name = name.c_str();
      s.rbName = *given ? given : call;  // Radio Browser search: the name abroad, the call sign in the US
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

// Automatic location: estimate it from the internet connection. Two free HTTPS services
// with no key, tried in turn; accurate to roughly the city, which is plenty for a 120–150 km
// station search. (A VPN on the router throws it off: use a fixed location then.)
static bool ipLookup(Job& j) {
  String body, country;
  JsonDocument d;
  if (getText("https://ipapi.co/json/", body) && !deserializeJson(d, body) && d["latitude"].is<double>()) {
    j.lat = d["latitude"];
    j.lon = d["longitude"];
    j.zip = (const char*)(d["postal"] | "");
    country = (const char*)(d["country_code"] | "");
    j.place = String((const char*)(d["city"] | "")) + ", " + (const char*)(d["region_code"] | d["region"] | "");
  } else if (getText("https://free.freeipapi.com/api/json", body) && !deserializeJson(d, body) &&
             d["latitude"].is<double>()) {
    j.lat = d["latitude"];
    j.lon = d["longitude"];
    j.zip = (const char*)(d["zipCode"] | "");
    country = (const char*)(d["countryCode"] | "");
    j.place = String((const char*)(d["cityName"] | "")) + ", " + (const char*)(d["regionCode"] | d["regionName"] | "");
  } else {
    j.error = "Couldn't estimate the location from the internet connection; set a ZIP code or use your phone's location";
    return false;
  }
  if (!philco::validCoords(j.lat, j.lon)) {
    j.error = "The location estimate came back empty; set a ZIP code or use your phone's location";
    return false;
  }
  country.toUpperCase();
  j.country = country;
  if (j.place == ", ") j.place = philco::coordsLabel(j.lat, j.lon).c_str();
  return true;
}

// A place name for coordinates (fixed coordinates or the phone's location), once per change,
// from OpenStreetMap's Nominatim (its policy: identify the app, at most one request a second,
// cache the answer, credit OpenStreetMap — the app shows the credit). The coordinates are
// what the search uses, so a failure only leaves the label as numbers.
static void reverseName(Job& j) {
  char url[160];
  snprintf(url, sizeof url, "https://nominatim.openstreetmap.org/reverse?format=jsonv2&zoom=10&lat=%.4f&lon=%.4f", j.lat,
           j.lon);
  WiFiClientSecure tls;
  tls.setInsecure();
  HTTPClient http;
  http.setTimeout(15000);
  http.setUserAgent("PhilcoRadio/" FW_VERSION " (github.com/sagron/philco-radio)");
  String body;
  if (http.begin(tls, url)) {
    if (http.GET() == 200) body = http.getString();
    http.end();
  }
  JsonDocument d;
  String label;
  if (body.length() && !deserializeJson(d, body)) {
    JsonObject a = d["address"];
    const char* town = a["city"] | a["town"] | a["village"] | a["hamlet"] | a["county"] | "";
    const char* iso = a["ISO3166-2-lvl4"] | "";  // "US-IL"
    const char* st = strncmp(iso, "US-", 3) == 0 ? iso + 3 : (const char*)(a["state"] | "");
    if (*town) label = String(town) + (*st ? String(", ") + st : String());
    if (j.zip.isEmpty() && strncmp(iso, "US-", 3) == 0) j.zip = (const char*)(a["postcode"] | "");
    String cc = (const char*)(a["country_code"] | "");
    cc.toUpperCase();
    if (cc.length() == 2) j.country = cc;
  }
  j.place = label.length() ? label : String(philco::coordsLabel(j.lat, j.lon).c_str());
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

static bool getVerified(const String& url, String& body) {
  WiFiClientSecure tls;
  tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  HTTPClient http;
  http.setTimeout(15000);
  http.setUserAgent("PhilcoRadio/" FW_VERSION);
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  if (code == 200) body = http.getString();
  http.end();
  return code == 200;
}

// Outside the US: the country's list from the station-data branch. Streamed, keeping only what's
// within range, and accepted only if every byte arrived and the SHA-256 matches index.json — a
// cut-off or garbled download is thrown away and retried later rather than half-used.
static bool fetchList(Job& j) {
  String idx;
  JsonDocument d;
  if (!getVerified(String(STATION_LIST_BASE) + "index.json", idx) || deserializeJson(d, idx)) {
    j.error = "Couldn't get the station-list index";
    return false;
  }
  JsonObject c = d["countries"][j.country];
  uint8_t want[32];
  size_t wantBytes = c["bytes"] | 0;
  if (c.isNull()) {
    j.error = "There's no local-station list for " + j.country + " yet; add stations yourself in the app";
    return false;
  }
  if (!philco::parseSha256(c["sha256"] | "", want) || !wantBytes || wantBytes > STATION_LIST_MAX_BYTES) {
    j.error = "The " + j.country + " station list has no checksum";
    return false;
  }
  j.listSource = (const char*)(c["source"] | "");
  WiFiClientSecure tls;
  tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(20000);
  http.setUserAgent("PhilcoRadio/" FW_VERSION);
  if (!http.begin(tls, String(STATION_LIST_BASE) + j.country + ".txt")) return false;
  int code = http.GET();
  if (code != 200) {
    j.error = "Station list download failed (" + String(code) + ")";
    http.end();
    return false;
  }
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  WiFiClient* st = http.getStreamPtr();
  std::string line;
  uint8_t buf[512];
  size_t total = 0;
  const float reach = (float)std::max(LOCAL_FM_KM, LOCAL_AM_KM);
  uint32_t lastData = millis();
  while ((http.connected() || st->available()) && total <= wantBytes) {
    int n = st->available();
    if (n <= 0) {
      if (millis() - lastData > 20000) break;
      delay(5);
      continue;
    }
    n = st->read(buf, n < (int)sizeof buf ? n : (int)sizeof buf);
    if (n <= 0) continue;
    lastData = millis();
    mbedtls_sha256_update(&sha, buf, n);
    total += n;
    for (int i = 0; i < n; i++) {
      char ch = (char)buf[i];
      if (ch == '\n') {
        philco::FccRecord r;
        if (j.recs.size() < MAX_RECORDS && philco::parseListLine(line, r) &&
            philco::distanceKm(j.lat, j.lon, r.lat, r.lon) <= reach) {
          j.recs.push_back(r);
          (r.band == philco::Band::FM ? j.fm : j.am)++;
        }
        line.clear();
      } else if (line.size() < 600) {
        line += ch;
      }
    }
  }
  http.end();
  uint8_t got[32];
  mbedtls_sha256_finish(&sha, got);
  mbedtls_sha256_free(&sha);
  if (total != wantBytes || memcmp(got, want, 32)) {
    log_w("Station list %s: %u of %u bytes, checksum %s", j.country.c_str(), (unsigned)total, (unsigned)wantBytes,
          memcmp(got, want, 32) ? "mismatch" : "ok");
    j.recs.clear();
    j.error = "The " + j.country + " station list arrived incomplete or corrupted; trying again later";
    return false;
  }
  if (j.recs.empty()) j.error = "The " + j.country + " list has no stations near " + j.place;
  return j.error.isEmpty();
}

static void task(void*) {
  Job& j = *job;
  if (j.needIp) ipLookup(j);
  if (j.ipOnly) {
    finished = true;
    vTaskDelete(nullptr);
    return;
  }
  if (j.error.isEmpty() && j.needReverse) reverseName(j);
  if (j.error.isEmpty() && j.needGeocode) {
    String body;
    if (getText(String(ZIP_GEOCODE_URL) + j.zip, body)) {
      JsonDocument d;
      if (!deserializeJson(d, body)) {
        JsonObject p = d["places"][0];
        j.lat = atof(p["latitude"] | "0");
        j.lon = atof(p["longitude"] | "0");
        j.place = String((const char*)(p["place name"] | "")) + ", " + (const char*)(p["state abbreviation"] | "");
        j.country = "US";
      }
    }
    if (j.lat == 0 && j.lon == 0) j.error = "ZIP code " + j.zip + " not found";
  }
  // Country unknown (no place lookup answered): the FCC, as before lists existed.
  if (j.error.isEmpty() && j.country.length() && j.country != "US") {
    fetchList(j);
  } else if (j.error.isEmpty()) {
    j.listSource = "FCC";
    bool ok = fetchFcc(j, FCC_FM_QUERY, LOCAL_FM_KM, j.fm);
    ok = fetchFcc(j, FCC_AM_QUERY, LOCAL_AM_KM, j.am) && ok;
    if (ok && j.recs.empty()) j.error = "The FCC lists no stations near " + (j.place.length() ? j.place : j.zip);
  }
  finished = true;
  vTaskDelete(nullptr);
}

static bool haveLocation() { return philco::validCoords(lat, lon); }

// ipOnly: just re-check the automatic location (weekly); otherwise a station search, finding
// the location first if it isn't known yet.
static void start(bool ipOnly = false) {
  job = new Job();
  job->gen = gen;
  job->zip = zip;
  job->lat = lat;
  job->lon = lon;
  job->place = place;
  job->country = country;
  job->ipOnly = ipOnly;
  if (ipOnly) job->needIp = true;
  else if (!haveLocation()) {
    if (mode == Mode::Auto) job->needIp = true;
    else if (source == "zip") job->needGeocode = true;
  } else if (place.isEmpty() || country.isEmpty()) {
    job->needReverse = true;
  }
  if (!ipOnly) job->recs.reserve(400);
  finished = false;
  running = true;
  if (!ipOnly)
    status = haveLocation() || source == "zip"
                 ? "Looking up stations near " + (place.length() ? place : zip.length() ? zip : String("you")) + "…"
                 : String("Finding where the radio is, then its local stations…");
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
  if (j->gen != gen) {  // the location changed while we were busy: start over
    delete j;
    requested = true;
    return;
  }
  if (j->needIp && j->error.isEmpty()) ipChecked = e;
  if (j->ipOnly) {  // weekly re-check of the automatic location
    if (!j->error.isEmpty()) retryAt = e + RETRY_AFTER;
    else if (mode == Mode::Auto && philco::locationMoved(lat, lon, j->lat, j->lon)) {
      lat = j->lat;
      lon = j->lon;
      place = j->place;
      zip = j->zip;
      country = j->country;
      state.zip = zip;
      gen++;
      requested = true;
      log_i("Location moved to %s: new station search", place.c_str());
    }
    delete j;
    savePrefs();
    touchState(false);
    return;
  }
  if (!j->error.isEmpty()) {
    status = j->error;
    retryAt = e + RETRY_AFTER;
  } else {
    lat = j->lat;
    lon = j->lon;
    place = j->place;
    country = j->country;
    listSource = j->listSource;
    if (j->zip.length() && source != "zip") {
      zip = j->zip;
      state.zip = zip;
    }
    auto groups = philco::pickLocal(j->recs, lat, lon, LOCAL_FM_KM, LOCAL_AM_KM);
    JsonDocument doc;
    doc["zip"] = zip;
    doc["place"] = place;
    doc["country"] = country;
    doc["source"] = listSource;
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
        if (!p.name.empty() && p.name != p.call) q["name"] = p.name;
        q["city"] = country.isEmpty() || country == "US" ? titleCase(p.city) : String(p.city.c_str());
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
    status = String(groups.size()) + " frequencies with local stations near " + place +
             (mode == Mode::Auto ? " (from your internet connection)" : "");
    log_i("Local stations (%s): %u frequencies (%d FM, %d AM records)", country.c_str(), (unsigned)groups.size(), j->fm,
          j->am);
  }
  delete j;
  savePrefs();
  touchState(false);
}

void begin() {
  prefs.begin("local", false);
  autoOn = prefs.getBool("auto", true);
  zip = prefs.getString("zip", state.zip);
  // A ZIP code set before automatic location existed stays as a fixed location.
  mode = (Mode)prefs.getUChar("mode", zip.length() ? (uint8_t)Mode::Fixed : (uint8_t)Mode::Auto);
  source = prefs.getString("src", mode == Mode::Fixed ? "zip" : "internet");
  ipChecked = prefs.getUInt("ipChk", 0);
  place = prefs.getString("place", "");
  country = prefs.getString("cc", "");
  listSource = prefs.getString("lsrc", "");
  lat = prefs.getDouble("lat", 0);
  lon = prefs.getDouble("lon", 0);
  updated = prefs.getUInt("upd", 0);
  status = prefs.getString("msg", status);
  loadTable();
}

// Forget the old location and its stations; the next search starts from the new one.
static void relocate() {
  gen++;
  stations.stations.clear();
  LittleFS.remove("/local.json");
  rev++;
  retryAt = 0;
  requested = true;
  savePrefs();
  touchState(false);
}

void setZip(const String& z) {
  if (z.isEmpty()) {  // clearing the ZIP code goes back to automatic
    setAutoLocation();
    return;
  }
  if (mode == Mode::Fixed && source == "zip" && z == zip) return;
  mode = Mode::Fixed;
  source = "zip";
  zip = z;
  state.zip = z;
  lat = lon = 0;  // geocode the new one
  place = "";
  country = "US";
  status = "Looking up ZIP code " + z + "…";
  relocate();
}

bool setCoords(double la, double lo, const char* from) {
  if (!philco::validCoords(la, lo)) return false;
  mode = Mode::Fixed;
  source = !strcmp(from ? from : "", "phone") ? "phone" : "coords";
  lat = la;
  lon = lo;
  zip = "";
  state.zip = "";
  place = "";  // named by the next search
  country = "";  // and its country found then
  status = "Looking up stations near " + String(philco::coordsLabel(la, lo).c_str()) + "…";
  relocate();
  return true;
}

void setAutoLocation() {
  mode = Mode::Auto;
  source = "internet";
  lat = lon = 0;
  zip = "";
  state.zip = "";
  place = "";
  country = "";
  status = "Finding where the radio is…";
  relocate();
}

void toJson(JsonObject o) {
  o["mode"] = mode == Mode::Auto ? "auto" : "fixed";
  o["source"] = source;
  if (mode == Mode::Fixed) {
    if (source == "zip") o["zip"] = zip;
    else {
      o["lat"] = lat;
      o["lon"] = lon;
    }
  }
}

void fromJson(JsonObjectConst o) {
  if (o.isNull()) return;
  if (strcmp(o["mode"] | "auto", "fixed")) setAutoLocation();
  else if (o["zip"].is<const char*>()) setZip(o["zip"].as<String>());
  else if (o["lat"].is<double>()) setCoords(o["lat"], o["lon"], o["source"] | "coords");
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
  o["mode"] = mode == Mode::Auto ? "auto" : "fixed";
  o["source"] = source;
  if (country.length()) o["country"] = country;
  if (listSource.length()) o["list"] = listSource;
  if (haveLocation()) {
    o["lat"] = round(lat * 10000) / 10000;
    o["lon"] = round(lon * 10000) / 10000;
  }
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
  if (!e || WiFi.status() != WL_CONNECTED) return;
  bool canSearch = haveLocation() || mode == Mode::Auto || (source == "zip" && zip.length());
  if (requested) {
    requested = false;
    if (canSearch) start();
    return;
  }
  if (retryAt && e < retryAt) return;
  if (canSearch && (!updated || e - updated >= MONTH) && (!state.power || !updated)) {
    start();  // first time, then monthly while the radio is off
    return;
  }
  // Automatic location: re-check weekly while the radio is off; a move redoes the search.
  if (mode == Mode::Auto && haveLocation() && e - ipChecked >= WEEK && !state.power) start(true);
}

}  // namespace local
