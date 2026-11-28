#include "radio_browser.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include "config.h"

namespace radiobrowser {

bool resolve(const String& uuid, String& urlOut, String& nameOut, bool& lastCheckOk) {
  if (uuid.isEmpty()) return false;
  WiFiClientSecure tls;
  tls.setInsecure();  // TODO: pin the Radio Browser CA; low risk (public, read-only data)
  HTTPClient http;
  http.setTimeout(5000);
  http.setUserAgent("PhilcoRadio/0.1");
  String url = String("https://") + RADIO_BROWSER_HOST + "/json/stations/byuuid/" + uuid;
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  if (code != 200) {
    log_w("Radio Browser %s -> HTTP %d", uuid.c_str(), code);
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
