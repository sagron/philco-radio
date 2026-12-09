#include "http_util.h"
#include "wiim_client.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include "url_util.h"

bool WiimClient::commandTo(const String& host, const String& cmd, String* response) {
  if (host.isEmpty()) return false;
  WiFiClientSecure tls;
  tls.setInsecure();  // self-signed certs on LinkPlay devices; LAN only
  HTTPClient http;
  http.setTimeout(3000);
  String url = "https://" + host + "/httpapi.asp?command=" + cmd;
  if (!http.begin(tls, url)) return false;
  int code = http.GET();
  bool ok = code == 200;
  if (ok && response && !httpcap::body(http, 32 * 1024, *response)) ok = false;  // any LAN device can answer here
  if (!ok) log_w("WiiM %s %s -> HTTP %d", host.c_str(), cmd.c_str(), code);
  http.end();
  return ok;
}

bool WiimClient::command(const String& cmd, String* response) { return commandTo(host_, cmd, response); }

bool WiimClient::playUrl(const String& url) {
  // The stream URL sits inside our own query string, so it must be percent-encoded.
  std::string enc = shantyman::urlEncode(url.c_str());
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
  out.vendor = (const char*)(doc["vendor"] | "");
  out.title = shantyman::hexDecode(doc["Title"] | "").c_str();
  out.artist = shantyman::hexDecode(doc["Artist"] | "").c_str();
  out.posMs = (uint32_t)max(0, num(doc["curpos"]));
  out.durMs = (uint32_t)max(0, num(doc["totlen"]));
  out.valid = true;
  return true;
}

bool WiimClient::getMeta(WiimStatus& out) {
  String body;
  if (!command("getMetaInfo", &body)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;
  JsonVariantConst m = doc["metaData"];
  auto clean = [](const char* v) { return (!v || !strcmp(v, "unknow") || !strcmp(v, "un_known")) ? "" : v; };
  out.album = clean(m["album"] | "");
  out.art = clean(m["albumArtURI"] | "");
  if (!out.art.startsWith("http")) out.art = "";
  return true;
}

bool WiimClient::playPause() { return command("setPlayerCmd:onepause"); }
bool WiimClient::seek(uint32_t sec) { return command("setPlayerCmd:seek:" + String(sec)); }

bool WiimClient::setTreble(int8_t v) {
  // No treble command is known for WiiM amps (they offer graphic/parametric EQ instead).
  log_i("TODO(bench): WiiM treble %d — no command yet; map to EQ bands if needed", v);
  return false;
}
// The bass knob sets the subwoofer level in dB (the WiiM's own sub level control).
bool WiimClient::setBass(int8_t v) { return command("setSubLPF:level:" + String(constrain((int)v, -15, 15))); }
bool WiimClient::setSubEnabled(bool on) { return command(String("setSubLPF:status:") + (on ? "1" : "0")); }
bool WiimClient::setBalance(float b) {
  char buf[16];
  snprintf(buf, sizeof buf, "%.2f", constrain(b, -1.0f, 1.0f));
  return command(String("setChannelBalance:") + buf);
}
bool WiimClient::setChannelMode(int m) { return command("setChannelMode:" + String(constrain(m, 0, 3))); }
bool WiimClient::setSubParam(const char* name, int v) { return command(String("setSubLPF:") + name + ":" + String(v)); }
bool WiimClient::getOutputMode(int& hardware) {
  String body;
  if (!command("getNewAudioOutputHardwareMode", &body)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;
  JsonVariantConst h = doc["hardware"];
  hardware = h.is<const char*>() ? atoi(h.as<const char*>()) : h.as<int>();
  return true;
}
bool WiimClient::setOutputMode(int hardware) { return command("setAudioOutputHardwareMode:" + String(hardware)); }
bool WiimClient::startBluetoothPairing() {
  // Switching to Bluetooth makes the amp discoverable on most LinkPlay devices.
  // TODO(bench): find the command that drops the current phone, if one exists.
  return switchMode("bluetooth");
}
