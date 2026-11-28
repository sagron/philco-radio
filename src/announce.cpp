#include "announce.h"

#include <LittleFS.h>
#include <WiFi.h>

#include "app_state.h"
#include "audio_fx.h"
#include "net_task.h"

namespace announce {

static const char* const IDS[] = {"am", "sw", "fm", "phono", "bluetooth", "usb", "network", "internet"};

bool validId(const char* id) {
  for (const char* x : IDS)
    if (!strcmp(x, id)) return true;
  return false;
}

const char* idForBand(int band) {
  static const char* const B[] = {"am", "sw", "fm"};  // philco::Band order
  return band >= 0 && band < 3 ? B[band] : "";
}

const char* idForSource(int source) {
  switch (static_cast<Source>(source)) {
    case Source::Phono: return "phono";
    case Source::Bluetooth: return "bluetooth";
    case Source::Usb: return "usb";
    case Source::Network: return "network";
    case Source::Internet: return "internet";
    default: return "";
  }
}

String clipPath(const char* id) {
  String custom = String("/announce/custom/") + id + ".mp3";
  if (LittleFS.exists(custom)) return custom;
  return String("/announce/") + id + ".mp3";
}

static void play(const char* id) {
  if (!validId(id) || WiFi.status() != WL_CONNECTED) return;
  fx::setStaticGain(1.0f);  // full listening volume for the voice
  // The WiiM fetches it from us; ?v= changes when a clip is replaced so it isn't cached.
  String url = "http://" + WiFi.localIP().toString() + "/announce/" + id + ".mp3?v=" +
               String((uint32_t)LittleFS.open(clipPath(id)).size());
  net::post(net::JobType::Announce, url.c_str());
}

static bool pendingPowerOn = false;

void mode(const char* id) {
  pendingPowerOn = false;  // a mode change right after switching on announces only the new mode
  if (state.announce && *id) play(id);
}

void powerOn() { pendingPowerOn = state.announce && state.announceOnPower; }

void loop() {
  if (!pendingPowerOn) return;
  pendingPowerOn = false;
  mode(state.source == Source::Radio ? idForBand(static_cast<int>(state.band)) : idForSource(static_cast<int>(state.source)));
}

void preview(const char* id) { play(id); }

void addStatus(JsonObject o) {
  o["on"] = state.announce;
  o["onPower"] = state.announceOnPower;
  JsonArray custom = o["custom"].to<JsonArray>();
  for (const char* id : IDS)
    if (LittleFS.exists(String("/announce/custom/") + id + ".mp3")) custom.add(id);
}

}  // namespace announce
