#include "web.h"
#include "announce.h"
#include "wx_alerts.h"

#include <LittleFS.h>
#include <WiFi.h>

#include "app_state.h"
#include "audio_fx.h"
#include "downloads.h"
#include "net_task.h"
#include "netlink.h"

namespace announce {

static const char* const IDS[] = {"am", "sw", "fm", "phono", "bluetooth", "usb", "network", "internet", "tv"};

// Voices on the radio (folders under data/announce/), with what the app shows. Both were made with
// ElevenLabs (tools/gen_elevenlabs.py) on its free plan, which asks for the credit in the name.
static const char* const VOICES[][2] = {
    {"el_hostess40s", "Radio hostess (1940s) \u00b7 elevenlabs.io"},
    {"el_british40s", "British announcer (1940s) \u00b7 elevenlabs.io"},
};
static const char* const DEFAULT_VOICE = "el_hostess40s";
// Voices built in before December 2026 (Kokoro, and the espeak robot): a radio set to one moves to
// the default.
static const char* const RETIRED[] = {"am_michael", "am_fenrir", "am_puck", "bm_george", "bm_fable",
                                      "af_heart",   "af_bella",  "bf_emma", "classic"};

static bool builtIn(const char* voice) {
  for (auto& v : VOICES)
    if (!strcmp(v[0], voice)) return true;
  return false;
}

bool validVoice(const char* voice) { return builtIn(voice) || downloads::hasVoice(voice); }

const char* defaultVoice() { return DEFAULT_VOICE; }

const char* savedVoice(const char* saved) {
  if (!*saved) return DEFAULT_VOICE;
  for (const char* r : RETIRED)
    if (!strcmp(r, saved)) return DEFAULT_VOICE;
  return saved;
}

bool validId(const char* id) {
  for (const char* x : IDS)
    if (!strcmp(x, id)) return true;
  for (const char* x : shantyman::wxClipIds())  // weather alerts
    if (!strcmp(x, id)) return true;
  return !strcmp(id, "wx-tone");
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

fs::FS& clipFile(const char* id, String& path) {
  if (!strcmp(id, "wx-tone")) {  // the same for every voice
    path = "/announce/wx-tone.mp3";
    return LittleFS;
  }
  path = String("/announce/custom/") + id + ".mp3";
  if (LittleFS.exists(path)) return LittleFS;
  const char* voice = state.announceVoice.c_str();
  if (!builtIn(voice)) {  // a downloaded voice: its own clips, weather ones included if it has them
    if (fs::FS* f = downloads::voiceClip(voice, id, path)) return *f;
  } else {
    path = String("/announce/") + voice + "/" + id + ".mp3";
    if (LittleFS.exists(path)) return LittleFS;
  }
  // Anything the voice leaves out (weather alerts, in some downloaded voices) is the default voice's.
  path = String("/announce/") + DEFAULT_VOICE + "/" + id + ".mp3";
  return LittleFS;
}

static String urlFor(const char* id) {
  // The WiiM fetches it from us; ?v= changes when a clip is replaced or the voice changes so it
  // isn't cached.
  String path;
  fs::FS& f = clipFile(id, path);
  return web::selfUrl(String("/announce/") + id + ".mp3?v=") + String((uint32_t)f.open(path).size()) +
         (path.startsWith("/announce/custom/") ? String("c") : "-" + state.announceVoice);
}

static void play(const char* id) {
  if (!validId(id) || !netlink::up()) return;
  fx::setStaticGain(1.0f);  // full listening volume for the voice
  net::post(net::JobType::Announce, urlFor(id).c_str());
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

void alert(const char* clipId, int volume) {
  if (!netlink::up()) return;
  fx::setStaticGain(1.0f);
  net::post(net::JobType::AlertVolume, "", volume);  // its own volume (the listening volume comes back after)
  net::post(net::JobType::Mute, "", 0);
  net::post(net::JobType::AlertClip, urlFor("wx-tone").c_str());
  if (validId(clipId)) net::post(net::JobType::AlertClip, urlFor(clipId).c_str());
  net::post(net::JobType::AlertVolume, "", -1);
  if (state.muted) net::post(net::JobType::Mute, "", 1);
}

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
  downloads::addVoices(voices);
  JsonArray custom = o["custom"].to<JsonArray>();
  for (const char* id : IDS)
    if (LittleFS.exists(String("/announce/custom/") + id + ".mp3")) custom.add(id);
}

}  // namespace announce
