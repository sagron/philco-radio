#include "http_util.h"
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
#include <map>

#include "app_state.h"
#include "checksum.h"
#include "config.h"
#include "fw_update.h"
#include "local_fcc.h"
#include "location.h"
#include "tiles.h"
#include "stream_health.h"
#include "netlink.h"
#include "mem.h"
#include "settings.h"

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

// The content location: a place picked on a screen (anyone, guests included) whose local
// stations the radio offers instead of its own location's. Off = follow the radio's location,
// which stays the admin's setting (and the clock's and schedules' reference).
struct Here {
  bool on = false;
  double lat = 0, lon = 0;
  String label, cc;
};
static Here here;
static bool useHere() { return here.on && shantyman::validCoords(here.lat, here.lon); }

// How far out local stations are looked for (FM; AM carries further, so a quarter more). A
// setting: big for a strong antenna feel and more choice, small for only what's really local.
static int rangeKm = LOCAL_FM_KM;
static int fmKm() { return rangeKm; }
static int amKm() { return rangeKm + rangeKm / 4; }

// Favourites waiting to be looked up ahead of time (one at a time, while nothing else runs).
static std::vector<Here> prefetchQueue;
static double lat = 0, lon = 0;
static uint32_t updated = 0, retryAt = 0, rev = 0, ipChecked = 0, gen = 0;
static bool requested = false;
static shantyman::StationTable stations;

struct Job {
  String zip, place, error, country, listSource;
  double lat = 0, lon = 0;
  bool needIp = false, ipOnly = false, needGeocode = false, needReverse = false;
  bool content = false;      // searching the content location, not the radio's own
  bool prefetch = false;     // a saved favourite looked up ahead of time: only the per-place cache
  bool listTried = false;    // a station list download was attempted (the US falls back to the FCC)
  bool resolveOnly = false;  // just pin down the radio's own location (while a content location is in use)
  uint32_t gen = 0;
  std::vector<shantyman::FccRecord> recs;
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
  prefs.putUShort("rng", rangeKm);
  prefs.putBool("hOn", here.on);
  prefs.putDouble("hLat", here.lat);
  prefs.putDouble("hLon", here.lon);
  prefs.putString("hLbl", here.label);
  prefs.putString("hCc", here.cc);
  prefs.putString("lsrc", listSource);
  prefs.putString("place", place);
  prefs.putDouble("lat", lat);
  prefs.putDouble("lon", lon);
  prefs.putUInt("upd", updated);
  prefs.putString("msg", status);
}

static void loadTable() {
  stations.stations.clear();
  JsonDocument doc;
  if (!settings::loadJson("/local.json", doc)) {
    for (JsonObject o : doc["stations"].as<JsonArray>()) {
      shantyman::Station s;
      if (!shantyman::bandFromName(o["band"] | "", s.band)) continue;
      s.khz = o["khz"] | 0;
      JsonObject p = o["picks"][0];
      if (p.isNull()) continue;
      const char* call = p["call"] | "";
      const char* given = p["name"] | "";
      String name = *given ? given : call;
      const char* city = p["city"] | "";
      if (*city) name += String(" · ") + city + ", " + (const char*)(p["st"] | "");
      s.name = name.c_str();
      const char* rb = p["rb"] | "";
      if (*rb) s.rbUuid = rb;  // the list found its stream
      else s.rbName = *given ? given : call;  // else search Radio Browser: the name abroad, the call sign in the US
      stations.stations.push_back(s);
    }
  }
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
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  if (code == 200 && !httpcap::body(http, 64 * 1024, body)) code = -1;  // a location answer is under 1 kB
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
  if (!shantyman::validCoords(j.lat, j.lon)) {
    j.error = "The location estimate came back empty; set a ZIP code or use your phone's location";
    return false;
  }
  country.toUpperCase();
  j.country = country;
  if (j.place == ", ") j.place = shantyman::coordsLabel(j.lat, j.lon).c_str();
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
  http.setUserAgent("ShantymanRadio/" FW_VERSION " (github.com/sagron/shantyman-radio)");
  String body;
  if (http.begin(tls, url)) {
    if (http.GET() != 200 || !httpcap::body(http, 64 * 1024, body)) body = "";
    http.end();
  }
  JsonDocument d;
  String label;
  if (body.length() && !deserializeJson(d, body)) {
    JsonObject a = d["address"];
    const char* town = a["city"] | a["town"] | a["village"] | a["hamlet"] | a["county"] | "";
    const char* iso = a["ISO3166-2-lvl4"] | "";  // "US-IL"
    // "Peoria, IL" in the US; "Lyon, FR" elsewhere (a state or region name there is often the town's own)
    String cc2 = (const char*)(a["country_code"] | "");
    cc2.toUpperCase();
    String st = strncmp(iso, "US-", 3) == 0 ? String(iso + 3) : cc2;
    if (*town) label = String(town) + (st.length() ? String(", ") + st : String());
    if (j.zip.isEmpty() && strncmp(iso, "US-", 3) == 0) j.zip = (const char*)(a["postcode"] | "");
    String cc = (const char*)(a["country_code"] | "");
    cc.toUpperCase();
    if (cc.length() == 2) j.country = cc;
  }
  if (j.content && j.place.length()) return;  // the picked place keeps the name it was picked by
  j.place = label.length() ? label : String(shantyman::coordsLabel(j.lat, j.lon).c_str());
}

// Stream the FCC text output line by line into j.recs.
static bool fetchFcc(Job& j, const char* base, int km, int& count) {
  int ld, lm, ls, od, om, os;
  shantyman::toDms(j.lat, ld, lm, ls);
  shantyman::toDms(j.lon, od, om, os);
  String url = String(base) + "&NS=" + (j.lat >= 0 ? "N" : "S") + "&dlat2=" + ld + "&mlat2=" + lm + "&slat2=" + ls +
               "&EW=" + (j.lon < 0 ? "W" : "E") + "&dlon2=" + od + "&mlon2=" + om + "&slon2=" + os + "&radius=" + km;
  WiFiClientSecure tls;
  tls.setInsecure();
  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(20000);
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  if (code != 200) {
    j.error = "FCC query failed (" + String(code) + ")";
    http.end();
    return false;
  }
  WiFiClient* st = http.getStreamPtr();
  std::string line;
  Scratch buf(512);
  if (!buf.ok()) {
    j.error = "Out of memory";
    http.end();
    return false;
  }
  uint32_t lastData = millis(), began = millis();
  while (http.connected() || st->available()) {
    if (millis() - began > 10 * 60 * 1000UL) {  // a trickling server can't hold the radio's network task forever
      j.error = "Download too slow";
      break;
    }
    int n = st->available();
    if (n <= 0) {
      if (millis() - lastData > 20000) break;
      delay(5);
      continue;
    }
    n = st->read(buf.data(), n < (int)buf.size() ? n : (int)buf.size());
    if (n <= 0) continue;
    lastData = millis();
    for (int i = 0; i < n; i++) {
      char c = buf.chars()[i];
      if (c == '\n') {
        shantyman::FccRecord r;
        if (j.recs.size() < MAX_RECORDS && shantyman::parseFccLine(line, r)) {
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
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  if (code == 200 && !httpcap::body(http, 2 * 1024 * 1024, body)) code = -1;
  http.end();
  return code == 200;
}

// Stations around the place from the station-data branch's map tiles: one or two small block
// indexes, then only the 2° tiles that reach within range (a few KB each). Each tile is streamed,
// keeping what's in range, and accepted only if every byte arrived and its SHA-256 matches the
// index; a cut-off or garbled tile fails the whole lookup, which is retried later.
static bool fetchTile(Job& j, const String& url, size_t wantBytes, const uint8_t want[32], float reach) {
  WiFiClientSecure tls;
  tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(20000);
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  if (!http.begin(tls, url)) return false;
  if (http.GET() != 200) {
    http.end();
    return false;
  }
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  WiFiClient* st = http.getStreamPtr();
  std::string line;
  std::vector<shantyman::FccRecord> got;
  Scratch buf(512);
  if (!buf.ok()) {
    mbedtls_sha256_free(&sha);
    j.error = "Out of memory";
    http.end();
    return false;
  }
  size_t total = 0;
  uint32_t lastData = millis();
  while ((http.connected() || st->available()) && total <= wantBytes) {
    int n = st->available();
    if (n <= 0) {
      if (millis() - lastData > 20000) break;
      delay(5);
      continue;
    }
    n = st->read(buf.data(), n < (int)buf.size() ? n : (int)buf.size());
    if (n <= 0) continue;
    lastData = millis();
    mbedtls_sha256_update(&sha, buf.data(), n);
    total += n;
    for (int i = 0; i < n; i++) {
      char ch = buf.chars()[i];
      if (ch == '\n') {
        shantyman::FccRecord r;
        if (j.recs.size() + got.size() < MAX_RECORDS && shantyman::parseListLine(line, r) &&
            shantyman::distanceKm(j.lat, j.lon, r.lat, r.lon) <= reach)
          got.push_back(r);
        line.clear();
      } else if (line.size() < 600) {
        line += ch;
      }
    }
  }
  http.end();
  uint8_t sum[32];
  mbedtls_sha256_finish(&sha, sum);
  mbedtls_sha256_free(&sha);
  if (total != wantBytes || memcmp(sum, want, 32)) {
    log_w("Tile %s: %u of %u bytes, checksum %s", url.c_str(), (unsigned)total, (unsigned)wantBytes,
          memcmp(sum, want, 32) ? "mismatch" : "ok");
    return false;
  }
  for (auto& r : got) {
    (r.band == shantyman::Band::FM ? j.fm : j.am)++;
    j.recs.push_back(std::move(r));
  }
  return true;
}

static bool fetchTiles(Job& j) {
  j.listTried = true;
  const float reach = (float)std::max(fmKm(), amKm());
  auto tiles = shantyman::tilesAround(j.lat, j.lon, reach);
  std::map<std::string, JsonDocument> blocks;  // block key → its index (null: none there)
  std::map<String, bool> credits;
  int found = 0;
  for (const auto& t : tiles) {
    std::string bk = shantyman::blockKey(t);
    if (!blocks.count(bk)) {
      String body;
      JsonDocument& d = blocks[bk];
      int code = 0;
      {
        WiFiClientSecure tls;
        tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
        HTTPClient http;
        http.setTimeout(15000);
        http.setUserAgent("ShantymanRadio/" FW_VERSION);
        if (http.begin(tls, String(STATION_LIST_BASE) + "t/" + bk.c_str() + ".json")) {
          code = http.GET();
          if (code == 200 && !httpcap::body(http, 2 * 1024 * 1024, body)) code = -1;
          http.end();
        }
      }
      if (code == 404) continue;  // no stations anywhere in that block
      if (code != 200 || deserializeJson(d, body)) {
        j.error = "Couldn't get the station index (" + String(code) + "); trying again later";
        return false;
      }
    }
    JsonDocument& d = blocks[bk];
    JsonObject meta = d["tiles"][shantyman::tileKey(t)];
    if (meta.isNull()) continue;  // no stations in that tile
    uint8_t want[32];
    size_t bytes = meta["bytes"] | 0;
    if (!shantyman::parseSha256(meta["sha256"] | "", want) || !bytes || bytes > STATION_LIST_MAX_BYTES) {
      j.error = "The station index has no checksum for a tile";
      return false;
    }
    String url = String(STATION_LIST_BASE) + "t/" + shantyman::tileKey(t).c_str() + ".txt";
    if (!fetchTile(j, url, bytes, want, reach)) {
      j.recs.clear();
      j.fm = j.am = 0;
      j.error = "Station data arrived incomplete or corrupted; trying again later";
      return false;
    }
    found++;
    for (JsonPair kv : d["sources"].as<JsonObject>()) credits[kv.value().as<String>()] = true;
  }
  j.listSource = "";
  for (const auto& c : credits) j.listSource += (j.listSource.length() ? "; " : "") + c.first;
  if (!found) {
    j.error = "There's no station data for this area yet; add stations yourself in the app";
    return false;
  }
  if (j.recs.empty()) {
    j.error = "No stations listed within " + String((int)reach) + " km of " + j.place;
    return false;
  }
  return true;
}

static void taskWork() {
  Job& j = *job;
  if (j.needIp) ipLookup(j);
  if (j.ipOnly) {
    finished = true;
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
    if (!shantyman::validCoords(j.lat, j.lon)) {
      j.lat = j.lon = 0;
      j.error = "ZIP code " + j.zip + " not found";
    }
  }
  if (j.resolveOnly) {
    // location found; no station search
  } else if (j.error.isEmpty() && fetchTiles(j)) {
    // the map tiles around the place (any country, borders included)
  } else if (j.listTried && (j.country == "US" || j.country.isEmpty())) {
    j.error = "";  // no usable tiles in the US (or the country isn't known): ask the FCC directly
    j.recs.clear();
    j.fm = j.am = 0;
    j.listSource = "FCC";
    bool ok = fetchFcc(j, FCC_FM_QUERY, fmKm(), j.fm);
    ok = fetchFcc(j, FCC_AM_QUERY, amKm(), j.am) && ok;
    if (ok && j.recs.empty()) j.error = "The FCC lists no stations near " + (j.place.length() ? j.place : j.zip);
  }
  finished = true;
}
static void task(void*) {
  taskWork();
  vTaskDelete(nullptr);  // the work's locals are gone by now: a task that deletes itself never runs its own destructors
}

static bool haveLocation() { return shantyman::validCoords(lat, lon); }

// Room for the usual number of records up front (only a head start: without it they still fit
// as they come, or the lookup stops at what fits).
static void reserveRecs(Job& j) {
  try {
    j.recs.reserve(400);
  } catch (const std::bad_alloc&) {
  }
}

static void startPrefetch(const Here& h) {
  job = new (std::nothrow) Job();
  if (!job) return;  // no memory just now: the next pick or check tries again
  job->gen = gen;
  job->content = job->prefetch = true;
  job->lat = h.lat;
  job->lon = h.lon;
  job->place = h.label;
  job->country = h.cc;
  job->needReverse = h.cc.isEmpty() || h.label.isEmpty();
  reserveRecs(*job);
  finished = false;
  running = true;
  if (xTaskCreatePinnedToCore(task, "local", 10240, nullptr, 1, nullptr, 0) != pdPASS) {
    delete job;
    job = nullptr;
    running = false;
  }
}

// ipOnly: just re-check the automatic location (weekly); otherwise a station search, finding
// the location first if it isn't known yet.
static void start(bool ipOnly = false, bool resolveOnly = false) {
  job = new (std::nothrow) Job();
  if (!job) {
    status = "The radio is short of memory just now: the lookup didn't start";
    touchState(false);
    return;
  }
  job->gen = gen;
  job->zip = zip;
  job->lat = lat;
  job->lon = lon;
  job->place = place;
  job->country = country;
  job->ipOnly = ipOnly;
  job->resolveOnly = resolveOnly;
  if (ipOnly) job->needIp = true;
  else if (!resolveOnly && useHere()) {
    job->content = true;
    job->lat = here.lat;
    job->lon = here.lon;
    job->place = here.label;
    job->country = here.cc;
    job->zip = "";
    job->needReverse = here.cc.isEmpty() || here.label.isEmpty();
  } else if (!haveLocation()) {
    if (mode == Mode::Auto) job->needIp = true;
    else if (source == "zip") job->needGeocode = true;
  } else if (place.isEmpty() || country.isEmpty()) {
    job->needReverse = true;
  }
  if (!ipOnly && !resolveOnly) reserveRecs(*job);
  finished = false;
  running = true;
  if (job->content)
    status = "Looking up stations near " + (here.label.length() ? here.label : String(shantyman::coordsLabel(here.lat, here.lon).c_str())) + "…";
  else if (!ipOnly && !resolveOnly)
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

static void writeGroups(JsonArray arr, const std::vector<shantyman::LocalFrequency>& groups, const String& cc) {
  for (const auto& g : groups) {
    JsonObject o = arr.add<JsonObject>();
    o["band"] = shantyman::bandInfo(g.band).name;
    o["khz"] = g.khz;
    JsonArray picks = o["picks"].to<JsonArray>();
    for (const auto& p : g.picks) {
      JsonObject q = picks.add<JsonObject>();
      q["call"] = p.call;
      if (!p.name.empty() && p.name != p.call) q["name"] = p.name;
      if (!p.rb.empty()) q["rb"] = p.rb;
      if (!p.types.empty()) q["types"] = p.types;
      q["city"] = cc.isEmpty() || cc == "US" ? titleCase(p.city) : String(p.city.c_str());
      q["st"] = p.state;
      q["km"] = (int)lroundf(p.km);
      q["kw"] = p.kw;
      if (p.service != "FM" && p.service != "AM" && !p.service.empty()) q["svc"] = p.service;
      if (p.daytimeOnly) q["day"] = true;
    }
  }
}

// Recent searches are kept per place (rounded to ~1 km), so switching between favourite places
// is instant and only a place not seen for a month is looked up again.
static constexpr int CACHE_MAX = 8;
static String cachePath(double la, double lo) {
  char b[48];
  snprintf(b, sizeof b, "/lc/%.2f_%.2f.json", la, lo);
  return b;
}
static void cachePrune() {
  File dir = LittleFS.open("/lc");
  if (!dir) return;
  std::vector<std::pair<time_t, String>> files;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) files.push_back({f.getLastWrite(), String("/lc/") + f.name()});
  dir.close();
  std::sort(files.begin(), files.end());
  for (size_t i = 0; i + CACHE_MAX < files.size(); i++) LittleFS.remove(files[i].second);
}
static bool fromCache(double la, double lo, String* placeOut = nullptr) {
  JsonDocument doc;
  bool ok = !settings::loadJson(cachePath(la, lo).c_str(), doc);  // settings: /lc/
  uint32_t e = epoch(), at = doc["updated"] | 0;
  if (!ok || !at || (e && e - at >= MONTH)) return false;
  if (!settings::saveJson("/local.json", doc)) return false;
  loadTable();
  updated = at;
  listSource = (const char*)(doc["source"] | "");
  retryAt = 0;
  rev++;
  status = String(stations.stations.size()) + " frequencies with local stations near " + (const char*)(doc["place"] | "");
  if (placeOut) *placeOut = (const char*)(doc["place"] | "");
  streams::checkNow(streams::LOCAL);
  return true;
}

static void finish() {
  Job* j = job;
  job = nullptr;
  running = false;
  uint32_t e = epoch();
  if (j->prefetch) {  // only fills the cache; what's playing is untouched
    if (j->error.isEmpty()) {
      auto groups = shantyman::pickLocal(j->recs, j->lat, j->lon, fmKm(), amKm());
      JsonDocument doc;
      doc["place"] = j->place;
      doc["country"] = j->country;
      doc["source"] = j->listSource;
      doc["updated"] = e;
      JsonArray arr = doc["stations"].to<JsonArray>();
      writeGroups(arr, groups, j->country);
      LittleFS.mkdir("/lc");
      File c = LittleFS.open(cachePath(j->lat, j->lon), "w");  // settings: /lc/
      if (c) {
        serializeJson(doc, c);
        c.close();
        cachePrune();
      }
      log_i("Favourite %s looked up ahead: %u frequencies", j->place.c_str(), (unsigned)groups.size());
    }
    delete j;
    return;
  }
  if (j->gen != gen) {  // the location changed while we were busy: start over
    delete j;
    requested = true;
    return;
  }
  if (j->needIp && j->error.isEmpty()) ipChecked = e;
  if (j->ipOnly) {  // weekly re-check of the automatic location
    if (!j->error.isEmpty()) retryAt = e + RETRY_AFTER;
    else if (mode == Mode::Auto && shantyman::locationMoved(lat, lon, j->lat, j->lon)) {
      lat = j->lat;
      lon = j->lon;
      place = j->place;
      zip = j->zip;
      country = j->country;
      state.zip = zip;
      gen++;
      if (!useHere()) requested = true;  // a picked content location stays as it is
      log_i("Location moved to %s", place.c_str());
    }
    delete j;
    savePrefs();
    touchState(false);
    return;
  }
  // The radio's own location, found (a search of it, or just resolving it).
  if (!j->content && j->error.isEmpty()) {
    lat = j->lat;
    lon = j->lon;
    place = j->place;
    country = j->country;
    if (j->zip.length() && source != "zip") {
      zip = j->zip;
      state.zip = zip;
    }
  }
  if (j->content && here.cc.isEmpty()) here.cc = j->country;
  if (j->content && here.label.isEmpty()) here.label = j->place;
  if (j->resolveOnly) {
    if (!j->error.isEmpty()) retryAt = e + RETRY_AFTER;
    delete j;
    savePrefs();
    touchState(false);
    return;
  }
  if (!j->error.isEmpty()) {
    status = j->error;
    retryAt = e + RETRY_AFTER;
  } else {
    const String cc = j->country;
    listSource = j->listSource;
    auto groups = shantyman::pickLocal(j->recs, j->lat, j->lon, fmKm(), amKm());
    JsonDocument doc;
    doc["zip"] = j->content ? String() : zip;
    doc["place"] = j->place;
    doc["country"] = cc;
    doc["source"] = listSource;
    doc["updated"] = e;
    JsonArray arr = doc["stations"].to<JsonArray>();
    writeGroups(arr, groups, cc);
    settings::saveJson("/local.json", doc);
    if (settings::saveJson(cachePath(j->lat, j->lon).c_str(), doc)) cachePrune();  // settings: /lc/
    loadTable();
    updated = e;
    retryAt = 0;
    rev++;
    streams::checkNow(streams::LOCAL);  // which of the new place's streams are on the air
    status = String(groups.size()) + " frequencies with local stations near " + j->place +
             (!j->content && mode == Mode::Auto ? " (from your internet connection)" : "");
    log_i("Local stations (%s): %u frequencies (%d FM, %d AM records)", cc.c_str(), (unsigned)groups.size(), j->fm,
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
  rangeKm = shantyman::clampRangeKm(prefs.getUShort("rng", LOCAL_FM_KM));
  listSource = prefs.getString("lsrc", "");
  here.on = prefs.getBool("hOn", false);
  here.lat = prefs.getDouble("hLat", 0);
  here.lon = prefs.getDouble("hLon", 0);
  here.label = prefs.getString("hLbl", "");
  here.cc = prefs.getString("hCc", "");
  lat = prefs.getDouble("lat", 0);
  lon = prefs.getDouble("lon", 0);
  updated = prefs.getUInt("upd", 0);
  status = prefs.getString("msg", status);
  loadTable();
}

// Forget the old location and its stations; the next search starts from the new one.
static void relocate() {
  gen++;
  if (useHere()) {  // the screens are showing a picked place: just pin down the radio's own
    retryAt = 0;
    savePrefs();
    touchState(false);
    return;
  }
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
  if (!shantyman::validCoords(la, lo)) return false;
  mode = Mode::Fixed;
  source = !strcmp(from ? from : "", "phone") ? "phone" : "coords";
  lat = la;
  lon = lo;
  zip = "";
  state.zip = "";
  place = "";  // named by the next search
  country = "";  // and its country found then
  status = "Looking up stations near " + String(shantyman::coordsLabel(la, lo).c_str()) + "…";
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

bool setHere(double la, double lo, const String& label, const String& cc) {
  if (!shantyman::validCoords(la, lo)) return false;
  String l = label.substring(0, 60), c = cc.substring(0, 2);
  c.toUpperCase();
  if (c.length() != 2 || !isalpha((unsigned char)c[0]) || !isalpha((unsigned char)c[1])) c = "";
  if (here.on && fabs(here.lat - la) < 0.005 && fabs(here.lon - lo) < 0.005 && (l.isEmpty() || here.label == l)) return true;
  here = {true, la, lo, l, c};  // no name (a device's location): named by the place lookup
  gen++;
  String cachedName;
  if (fromCache(la, lo, &cachedName)) {
    if (here.label.isEmpty()) here.label = cachedName;
  } else {
    stations.stations.clear();
    LittleFS.remove("/local.json");
    rev++;
    retryAt = 0;
    requested = true;
    status = "Looking up stations near " + (l.length() ? l : String(shantyman::coordsLabel(la, lo).c_str())) + "…";
  }
  savePrefs();
  touchState(false);
  return true;
}

// A favourite saved on a screen: look it up now if its cached stations are missing or old, so
// picking it later is instant. Skipped for the place in use and for ones already queued.
bool prefetch(double la, double lo, const String& label, const String& cc) {
  if (!shantyman::validCoords(la, lo)) return false;
  if (useHere() && fabs(here.lat - la) < 0.005 && fabs(here.lon - lo) < 0.005) return true;
  File f = LittleFS.open(cachePath(la, lo), "r");
  if (f) {
    JsonDocument filter, doc;
    filter["updated"] = true;
    bool ok = !deserializeJson(doc, f, DeserializationOption::Filter(filter));
    f.close();
    uint32_t e = epoch(), at = doc["updated"] | 0;
    if (ok && at && (!e || e - at < MONTH - WEEK)) return true;  // fresh enough
  }
  for (const auto& q : prefetchQueue)
    if (fabs(q.lat - la) < 0.005 && fabs(q.lon - lo) < 0.005) return true;
  if (prefetchQueue.size() >= CACHE_MAX) return false;
  String c = cc.substring(0, 2);
  c.toUpperCase();
  if (c.length() != 2 || !isalpha((unsigned char)c[0]) || !isalpha((unsigned char)c[1])) c = "";
  prefetchQueue.push_back({true, la, lo, label.substring(0, 60), c});
  return true;
}

// A new range: what's saved per place no longer applies, so it's all looked up again.
void setRange(int km) {
  km = shantyman::clampRangeKm(km);
  if (km == rangeKm) return;
  rangeKm = km;
  File dir = LittleFS.open("/lc");
  std::vector<String> old;
  if (dir) {
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) old.push_back(String("/lc/") + f.name());
    dir.close();
  }
  for (const auto& p : old) LittleFS.remove(p);
  gen++;
  stations.stations.clear();
  LittleFS.remove("/local.json");
  rev++;
  retryAt = 0;
  requested = true;
  status = "Looking up stations within " + String(km) + " km…";
  savePrefs();
  touchState(false);
}
int range() { return rangeKm; }

void clearHere() {
  if (!here.on) return;
  here.on = false;
  gen++;
  if (!(haveLocation() && fromCache(lat, lon))) {
    stations.stations.clear();
    LittleFS.remove("/local.json");
    rev++;
    retryAt = 0;
    requested = true;
  }
  savePrefs();
  touchState(false);
}

bool systemLocation(double& la, double& lo, String& label, String& cc) {
  la = lat;
  lo = lon;
  label = place;
  cc = country;
  return haveLocation();
}

bool contentLocation(double& la, double& lo, String& label, String& cc) {
  if (!useHere()) return systemLocation(la, lo, label, cc);
  la = here.lat;
  lo = here.lon;
  label = here.label.length() ? here.label : String(shantyman::coordsLabel(here.lat, here.lon).c_str());
  cc = here.cc;
  return true;
}

void addPlace(JsonObject o) {
  double la, lo;
  String label, cc;
  bool have = contentLocation(la, lo, label, cc);
  o["picked"] = useHere();
  if (have) {
    o["lat"] = round(la * 1000) / 1000;
    o["lon"] = round(lo * 1000) / 1000;
  }
  o["label"] = label;
  if (cc.length()) o["cc"] = cc;
  o["sys"] = place;
  if (country.length()) o["sysCc"] = country;
  o["range"] = rangeKm;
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
const shantyman::StationTable& table() { return stations; }
uint32_t revision() { return rev; }

String json() {
  String s;
  settings::Read r = settings::readText("/local.json", s);
  return r == settings::Read::Missing ? String("{\"stations\":[]}") : s;  // "" if it couldn't be read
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
  o["range"] = rangeKm;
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
  if (!e || !netlink::up()) return;
  bool canSearch = useHere() || haveLocation() || mode == Mode::Auto || (source == "zip" && zip.length());
  if (requested) {
    requested = false;
    if (canSearch) start();
    return;
  }
  // Favourites waiting for a look-up ahead of time, one per minute at most.
  if (!prefetchQueue.empty()) {
    Here h = prefetchQueue.front();
    prefetchQueue.erase(prefetchQueue.begin());
    startPrefetch(h);
    return;
  }
  if (retryAt && e < retryAt) return;
  // A picked place is in use but the radio's own location isn't known yet (the clock, weather
  // and schedules want it): find it without searching its stations.
  bool sysResolvable = mode == Mode::Auto || (source == "zip" && zip.length()) || haveLocation();
  if (useHere() && sysResolvable && (!haveLocation() || place.isEmpty())) {
    start(false, true);
    return;
  }
  if (canSearch && (!updated || e - updated >= MONTH) && (!state.power || !updated)) {
    start();  // first time, then monthly while the radio is off
    return;
  }
  // Automatic location: re-check weekly while the radio is off; a move redoes the search.
  if (mode == Mode::Auto && haveLocation() && e - ipChecked >= WEEK && !state.power) start(true);
}

}  // namespace local
