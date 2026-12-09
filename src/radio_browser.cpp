#include "http_util.h"
#include "radio_browser.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include <mutex>

#include "config.h"
#include "url_util.h"
#include "local_fcc.h"

namespace radiobrowser {

// Station logos ("favicon" in the directory) for the stream URLs seen lately, so whatever plays
// can show its logo when the stream itself carries no artwork.
static constexpr int LOGOS = 12;
static String logoUrl[LOGOS], logoArt[LOGOS];
static int logoNext = 0;
static std::mutex logoLock;
static void noteLogo(const String& url, const char* art) {
  if (!art || strncmp(art, "http", 4) != 0) return;
  std::lock_guard<std::mutex> g(logoLock);
  logoUrl[logoNext] = url;
  logoArt[logoNext] = art;
  logoNext = (logoNext + 1) % LOGOS;
}
String logoFor(const String& url) {
  std::lock_guard<std::mutex> g(logoLock);
  for (int i = 0; i < LOGOS; i++)
    if (logoUrl[i] == url) return logoArt[i];
  return "";
}

// Fetch a JSON array of stations; fills up to `max` URLs. Returns the count.
static int fetch(const String& path, String* urls, int max, String* firstName, bool* firstCheckOk) {
  WiFiClientSecure tls;
  tls.setInsecure();  // public, read-only directory data; streams are checked when played
  HTTPClient http;
  http.setTimeout(5000);
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  String url = String("https://") + RADIO_BROWSER_HOST + path;
  if (!http.begin(tls, url)) return 0;
  int code = http.GET();
  if (code != 200) {
    log_w("Radio Browser %s -> HTTP %d", path.c_str(), code);
    http.end();
    return 0;
  }
  // Only keep the fields we need; station records can be large.
  JsonDocument filter;
  filter[0]["url_resolved"] = true;
  filter[0]["url"] = true;
  filter[0]["name"] = true;
  filter[0]["lastcheckok"] = true;
  filter[0]["favicon"] = true;
  String body;  // a few kB, chunked or not
  if (!httpcap::body(http, 256 * 1024, body)) body = "";
  http.end();
  JsonDocument doc;
  if (deserializeJson(doc, body, DeserializationOption::Filter(filter))) return 0;
  int n = 0;
  for (JsonObject s : doc.as<JsonArray>()) {
    if (n >= max) break;
    const char* resolved = s["url_resolved"] | "";
    String u = strlen(resolved) ? resolved : (const char*)(s["url"] | "");
    if (u.isEmpty()) continue;
    if (n == 0) {
      if (firstName) *firstName = (const char*)(s["name"] | "");
      if (firstCheckOk) *firstCheckOk = (s["lastcheckok"] | 0) == 1;
    }
    noteLogo(u, s["favicon"] | "");
    urls[n++] = u;
  }
  return n;
}

bool resolve(const String& uuid, String& urlOut, String& nameOut, bool& lastCheckOk) {
  if (uuid.isEmpty()) return false;
  return fetch("/json/stations/byuuid/" + uuid, &urlOut, 1, &nameOut, &lastCheckOk) == 1;
}

int search(const String& name, String* urlsOut, int max, String* firstNameOut) {
  if (name.isEmpty() || max <= 0) return 0;
  // A US call sign (local stations from the FCC list): search US stations by name, then by
  // tag (many listings carry the call sign only as a tag).
  std::string base;
  if (shantyman::usCallSign(name.c_str(), &base)) {
    std::string enc = shantyman::urlEncode(base.c_str());
    String q = String("&countrycode=US&hidebroken=true&order=clickcount&reverse=true&limit=") + String(max);
    int n = fetch(String("/json/stations/search?name=") + enc.c_str() + q, urlsOut, max, firstNameOut, nullptr);
    if (n == 0) {
      String low = base.c_str();
      low.toLowerCase();
      n = fetch(String("/json/stations/search?tag=") + shantyman::urlEncode(low.c_str()).c_str() + q, urlsOut, max,
                firstNameOut, nullptr);
    }
    if (n > 0) return n;
  }
  std::string enc = shantyman::urlEncode(name.c_str());
  return fetch(String("/json/stations/byname/") + enc.c_str() + "?hidebroken=true&order=clickcount&reverse=true&limit=" +
                   String(max),
               urlsOut, max, firstNameOut, nullptr);
}

int searchTag(const String& tag, String* urlsOut, int max, String* firstNameOut, int skip) {
  if (tag.isEmpty() || max <= 0) return 0;
  String low = tag;
  low.toLowerCase();
  low.trim();
  std::string enc = shantyman::urlEncode(low.c_str());
  return fetch(String("/json/stations/bytag/") + enc.c_str() + "?hidebroken=true&order=clickcount&reverse=true&limit=" + String(max) +
                   "&offset=" + String(skip < 0 ? 0 : skip),
               urlsOut, max, firstNameOut, nullptr);
}

bool searchByName(const String& name, String& urlOut, String& nameOut, bool& lastCheckOk) {
  lastCheckOk = true;
  return search(name, &urlOut, 1, &nameOut) == 1;
}

}  // namespace radiobrowser
