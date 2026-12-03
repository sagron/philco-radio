#include "weather.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include <atomic>
#include <cctype>
#include <cmath>

#include "app_state.h"
#include "config.h"
#include "fw_update.h"
#include "local_stations.h"
#include "netlink.h"

namespace weather {

struct Now {
  bool ok = false;
  float t = 0;         // °C
  int code = -1;       // WMO weather code
  bool day = true;
  int32_t off = 0;     // the place's UTC offset, seconds (its local time on the screens)
  char tz[8] = "";     // its time-zone abbreviation ("CST", "GMT+1")
  double lat = 0, lon = 0;  // where this is for
};
static Now sys, here;
static std::atomic<bool> busy{false};
static uint32_t lastFetch = 0;
static constexpr uint32_t EVERY_MS = 30UL * 60 * 1000, RETRY_MS = 5UL * 60 * 1000;

static bool fetch(double lat, double lon, Now& out) {
  char url[200];
  snprintf(url, sizeof url,
           "https://api.open-meteo.com/v1/forecast?latitude=%.3f&longitude=%.3f"
           "&current=temperature_2m,weather_code,is_day&timezone=auto",
           lat, lon);
  WiFiClientSecure tls;
  tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  HTTPClient http;
  http.setTimeout(10000);
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  if (!http.begin(tls, url)) return false;
  bool ok = false;
  if (http.GET() == 200) {
    JsonDocument filter;
    filter["utc_offset_seconds"] = true;
    filter["timezone_abbreviation"] = true;
    filter["current"]["temperature_2m"] = true;
    filter["current"]["weather_code"] = true;
    filter["current"]["is_day"] = true;
    JsonDocument d;
    if (!deserializeJson(d, http.getStream(), DeserializationOption::Filter(filter)) &&
        d["current"]["temperature_2m"].is<float>()) {
      out.t = d["current"]["temperature_2m"];
      out.code = d["current"]["weather_code"] | -1;
      out.day = (d["current"]["is_day"] | 1) != 0;
      int32_t off = d["utc_offset_seconds"] | 0;
      out.off = off >= -14 * 3600 && off <= 14 * 3600 ? off : 0;
      const char* ab = d["timezone_abbreviation"] | "";
      size_t k = 0;
      for (; *ab && k + 1 < sizeof out.tz; ab++)  // letters, digits, + and - only
        if (isalnum((unsigned char)*ab) || *ab == '+' || *ab == '-') out.tz[k++] = *ab;
      out.tz[k] = 0;
      out.lat = lat;
      out.lon = lon;
      out.ok = true;
      ok = true;
    }
  }
  http.end();
  return ok;
}

struct Want {
  double sLat, sLon, hLat, hLon;
  bool s, h;
};
static Want want;
static Now gotSys, gotHere;
static std::atomic<bool> done{false};

static void task(void*) {
  gotSys = sys;
  gotHere = here;
  if (want.s) fetch(want.sLat, want.sLon, gotSys);
  // The same place twice (no place picked): one request does for both.
  if (want.h) {
    if (want.s && fabs(want.hLat - want.sLat) < 0.05 && fabs(want.hLon - want.sLon) < 0.05) gotHere = gotSys;
    else fetch(want.hLat, want.hLon, gotHere);
  }
  done = true;
  busy = false;
  vTaskDelete(nullptr);
}

static bool moved(const Now& n, double la, double lo) {
  return !n.ok || fabs(n.lat - la) > 0.05 || fabs(n.lon - lo) > 0.05;
}

void loop(uint32_t now) {
  if (done.exchange(false)) {
    bool changed = gotSys.ok != sys.ok || gotSys.t != sys.t || gotHere.t != here.t || gotHere.code != here.code ||
                   gotSys.code != sys.code || gotHere.lat != here.lat;
    sys = gotSys;
    here = gotHere;
    if (changed) touchState(false);
  }
  if (busy || !netlink::up()) return;
  static uint32_t lastCheck = 0;
  if (lastCheck && now - lastCheck < 3000) return;
  lastCheck = now;
  double sLat, sLon, hLat, hLon;
  String l, c;
  bool s = local::systemLocation(sLat, sLon, l, c);
  bool h = local::contentLocation(hLat, hLon, l, c);
  if (!s && !h) return;
  bool due = !lastFetch || now - lastFetch >= ((sys.ok || here.ok) ? EVERY_MS : RETRY_MS);
  bool changed = (s && moved(sys, sLat, sLon)) || (h && moved(here, hLat, hLon));
  // A place change is fetched at once, but no more than once a minute (a guest flicking
  // through favourites doesn't turn into a stream of requests).
  if (!due && !(changed && now - lastFetch >= 60000)) return;
  lastFetch = now ? now : 1;
  want = {sLat, sLon, hLat, hLon, s, h};
  busy = true;
  if (xTaskCreatePinnedToCore(task, "weather", 8192, nullptr, 1, nullptr, 0) != pdPASS) busy = false;
}

static void put(JsonObject o, const Now& n) {
  o["t"] = roundf(n.t * 10) / 10;
  o["code"] = n.code;
  o["day"] = n.day;
  o["off"] = n.off;
  if (n.tz[0]) o["tz"] = n.tz;
}

void addState(JsonObject o) {
  if (sys.ok) put(o["sys"].to<JsonObject>(), sys);
  if (here.ok) put(o["here"].to<JsonObject>(), here);
}

}  // namespace weather
