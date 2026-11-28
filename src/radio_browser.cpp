#include "radio_browser.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include "config.h"
#include "url_util.h"

namespace radiobrowser {

static bool fetchFirst(const String& path, String& urlOut, String& nameOut, bool& lastCheckOk);

bool resolve(const String& uuid, String& urlOut, String& nameOut, bool& lastCheckOk) {
  if (uuid.isEmpty()) return false;
  return fetchFirst("/json/stations/byuuid/" + uuid, urlOut, nameOut, lastCheckOk);
}

bool searchByName(const String& name, String& urlOut, String& nameOut, bool& lastCheckOk) {
  if (name.isEmpty()) return false;
  std::string enc = philco::urlEncode(name.c_str());
  return fetchFirst(String("/json/stations/byname/") + enc.c_str() +
                        "?hidebroken=true&order=clickcount&reverse=true&limit=1",
                    urlOut, nameOut, lastCheckOk);
}

static bool fetchFirst(const String& path, String& urlOut, String& nameOut, bool& lastCheckOk) {
  WiFiClientSecure tls;
  tls.setInsecure();  // TODO: pin the Radio Browser CA; low risk (public, read-only data)
  HTTPClient http;
  http.setTimeout(5000);
  http.setUserAgent("PhilcoRadio/0.1");
  String url = String("https://") + RADIO_BROWSER_HOST + path;
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  if (code != 200) {
    log_w("Radio Browser %s -> HTTP %d", path.c_str(), code);
    http.end();
    return false;
  }
  // Only keep the fields we need; station records can be large.
  JsonDocument filter;
  filter[0]["url_resolved"] = true;
  filter[0]["url"] = true;
  filter[0]["name"] = true;
  filter[0]["lastcheckok"] = true;
  // getString() handles chunked responses; the record is only a few kB.
  String body = http.getString();
  http.end();
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body, DeserializationOption::Filter(filter));
  if (err || doc.as<JsonArray>().size() == 0) return false;
  JsonObject s = doc[0];
  const char* resolved = s["url_resolved"] | "";
  urlOut = strlen(resolved) ? resolved : (const char*)(s["url"] | "");
  nameOut = (const char*)(s["name"] | "");
  lastCheckOk = (s["lastcheckok"] | 0) == 1;
  return !urlOut.isEmpty();
}

}  // namespace radiobrowser
