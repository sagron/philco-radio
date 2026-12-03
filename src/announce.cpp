#include "web.h"
#include "announce.h"

#include <LittleFS.h>
#include <WiFi.h>

#include "app_state.h"
#include "audio_fx.h"
#include "net_task.h"
#include "netlink.h"

namespace announce {

static const char* const IDS[] = {"am", "sw", "fm", "phono", "bluetooth", "usb", "network", "internet", "tv"};

// Voices on the radio (folders under data/announce/), with what the app shows.
static const char* const VOICES[][2] = {
    {"am_michael", "Michael (American)"}, {"am_fenrir", "Fenrir (American, deeper)"}, {"am_puck", "Puck (American, brighter)"},
    {"bm_george", "George (British)"},    {"bm_fable", "Fable (British, lighter)"},  {"af_heart", "Heart (American)"},
    {"af_bella", "Bella (American)"},     {"bf_emma", "Emma (British)"},             {"classic", "Classic robot"},
};
static const char* const DEFAULT_VOICE = "am_michael";

bool validVoice(const char* voice) {
  for (auto& v : VOICES)
    if (!strcmp(v[0], voice)) return true;
  return false;
}

bool validId(const char* id) {
  for (const char* x : IDS)
    if (!strcmp(x, id)) return true;
  return false;
}

const char* idForBand(int band) {
  static const char* const B[] = {"am", "sw", "fm"};  // shantyman::Band order
  return band >= 0 && band < 3 ? B[band] : "";
}

const char* idForSource(int source) {
  switch (static_cast<Source>(source)) {
    case Source::Phono: return "phono";
    case Source::Bluetooth: return "bluetooth";
    case Source::Usb: return "usb";
    case Source::Network: return "network";
    case Source::Internet: return "internet";
    case Source::Tv: return "tv";
    default: return "";
  }
}

String clipPath(const char* id) {
  String custom = String("/announce/custom/") + id + ".mp3";
  if (LittleFS.exists(custom)) return custom;
  String mine = String("/announce/") + state.announceVoice + "/" + id + ".mp3";
  if (LittleFS.exists(mine)) return mine;
  return String("/announce/") + DEFAULT_VOICE + "/" + id + ".mp3";
}

static void play(const char* id) {
  if (!validId(id) || !netlink::up()) return;
  fx::setStaticGain(1.0f);  // full listening volume for the voice
  // The WiiM fetches it from us; ?v= changes when a clip is replaced or the voice changes so it
  // isn't cached.
  String path = clipPath(id);
  String url = web::selfUrl(String("/announce/") + id + ".mp3?v=") + String((uint32_t)LittleFS.open(path).size()) +
               (path.startsWith("/announce/custom/") ? String("c") : "-" + state.announceVoice);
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
  o["voice"] = state.announceVoice;
  JsonArray voices = o["voices"].to<JsonArray>();
  for (auto& v : VOICES) {
    JsonObject x = voices.add<JsonObject>();
    x["id"] = v[0];
    x["name"] = v[1];
  }
  JsonArray custom = o["custom"].to<JsonArray>();
  for (const char* id : IDS)
    if (LittleFS.exists(String("/announce/custom/") + id + ".mp3")) custom.add(id);
}

}  // namespace announce
