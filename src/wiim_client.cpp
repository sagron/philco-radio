#include "wiim_client.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include "url_util.h"

bool WiimClient::command(const String& cmd, String* response) {
  if (host_.isEmpty()) return false;
  WiFiClientSecure tls;
  tls.setInsecure();  // self-signed cert on the amp; LAN only
  HTTPClient http;
  http.setTimeout(3000);
  String url = "https://" + host_ + "/httpapi.asp?command=" + cmd;
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  bool ok = code == 200;
  if (ok && response) *response = http.getString();
  if (!ok) log_w("WiiM %s -> HTTP %d", cmd.c_str(), code);
  http.end();
  return ok;
}

bool WiimClient::playUrl(const String& url) {
  // The stream URL sits inside our own query string, so it must be percent-encoded.
  std::string enc = philco::urlEncode(url.c_str());
  return command(String("setPlayerCmd:play:") + enc.c_str());
}

bool WiimClient::playPreset(uint8_t n) { return command("MCUKeyShortClick:" + String(n)); }
bool WiimClient::setVolume(int v) { return command("setPlayerCmd:vol:" + String(constrain(v, 0, 100))); }
bool WiimClient::setMute(bool m) { return command(String("setPlayerCmd:mute:") + (m ? "1" : "0")); }
bool WiimClient::stop() { return command("setPlayerCmd:stop"); }
bool WiimClient::next() { return command("setPlayerCmd:next"); }
bool WiimClient::prev() { return command("setPlayerCmd:prev"); }
bool WiimClient::switchMode(const char* mode) { return command(String("setPlayerCmd:switchmode:") + mode); }

bool WiimClient::getStatus(WiimStatus& out) {
  String body;
  if (!command("getPlayerStatus", &body)) {
    out.valid = false;
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, body)) {
    out.valid = false;
    return false;
  }
  // LinkPlay returns most numbers as strings, but don't rely on it.
  auto num = [](JsonVariantConst v) -> int {
    if (v.is<const char*>()) return atoi(v.as<const char*>());
    return v.as<int>();
  };
  out.volume = num(doc["vol"]);
  out.muted = num(doc["mute"]) != 0;
  out.mode = num(doc["mode"]);
  out.status = (const char*)(doc["status"] | "");
  out.title = philco::hexDecode(doc["Title"] | "").c_str();
  out.artist = philco::hexDecode(doc["Artist"] | "").c_str();
  out.valid = true;
  return true;
}

bool WiimClient::setTreble(int8_t v) {
  log_i("TODO(bench): WiiM treble %d — command not confirmed yet", v);
  return false;
}
bool WiimClient::setBass(int8_t v) {
  log_i("TODO(bench): WiiM bass %d — command not confirmed yet", v);
  return false;
}
bool WiimClient::setSubEnabled(bool on) {
  // The sub speaker relay already gives a hard on/off; this would also mute the sub out.
  log_i("TODO(bench): WiiM sub %s — command not confirmed yet", on ? "on" : "off");
  return false;
}
bool WiimClient::startBluetoothPairing() {
  // Switching to Bluetooth makes the amp discoverable on most LinkPlay devices.
  // TODO(bench): find the command that drops the current phone, if one exists.
  return switchMode("bluetooth");
}
