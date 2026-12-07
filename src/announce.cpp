#include "web.h"
#include "announce.h"
#include "wx_alerts.h"

#include <LittleFS.h>
#include <WiFi.h>

#include "app_state.h"
#include "audio_fx.h"
#include "commands.h"
#include "downloads.h"
#include "net_task.h"
#include "netlink.h"
#include "power.h"

namespace announce {

// Modes ("Announce mode changes"): said before the new mode plays.
static const char* const IDS[] = {"am", "sw", "fm", "phono", "bluetooth", "usb", "network", "internet", "tv"};
// Other changes ("Announce other changes"): said over what's playing, which then carries on. The
// phrases are in tools/gen_announcements.py (CLIPS) and the app (CLIPS in data/index.html).
static const char* const EVENTS[] = {"power-on", "power-off", "mute-on",  "mute-off",  "vol-up",
                                     "vol-down", "sleep-15",  "sleep-30", "sleep-60",  "sleep-on",
                                     "sleep-off", "pairing",  "lights-on", "lights-off", "restart"};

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
  for (const char* x : EVENTS)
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

static bool hasClip(const char* id) {
  String path;
  fs::FS& f = clipFile(id, path);
  return f.exists(path);
}

static const char* currentMode() {
  return state.source == Source::Radio ? idForBand(static_cast<int>(state.band)) : idForSource(static_cast<int>(state.source));
}

// After clips have taken the amp over: back to what was playing, or to pairing if it was pairing.
static void resumeAfter() {
  if (state.pairing) net::post(net::JobType::PairBluetooth);
  else cmd::resumeSource();
}

// Says the clips in turn, once the amp is on. What's playing is muted first, so none of it is heard
// at the announcement volume or while the radio is muted; each clip then takes the amp over and is
// heard (unmuted) at the announcement volume, whatever the listening volume. The listening volume
// and the radio's mute come back after. resume: what was playing starts again after them.
static void speak(const char* const* ids, int n, bool resume) {
  if (!n || !netlink::up()) return;
  fx::setStaticGain(1.0f);
  if (!power::audioReady()) net::post(net::JobType::AwaitAudio, "", 8000);  // switching on: the amp settles first
  net::post(net::JobType::Mute, "", 1);
  net::post(net::JobType::HoldVolume, "", state.announceVol);
  for (int i = 0; i < n; i++) net::post(net::JobType::Announce, urlFor(ids[i]).c_str(), 1);
  net::post(net::JobType::HoldVolume, "", -1);
  net::post(net::JobType::Mute, "", state.muted ? 1 : 0);
  if (resume) resumeAfter();
}

static int quiet = 0;
Quiet::Quiet() { quiet++; }
Quiet::~Quiet() { quiet--; }

// Switching on: "Power on", then the mode, said together once the amp is ready (main loop), so a
// mode picked to switch it on is said after "Power on" and only once.
static bool powerOnPending = false, powerOnQuiet = false;
static String powerOnMode, powerOnEvent;

void mode(const char* id) {
  if (powerOnPending) {
    powerOnMode = id;
    return;
  }
  if (state.announce && *id) speak(&id, 1, false);  // the new mode starts after it
}

void powerOn() {
  powerOnPending = true;
  powerOnQuiet = quiet > 0;
  powerOnMode = powerOnEvent = "";
}

bool event(const char* id, bool resume) {
  if (!state.announceEvents || quiet || !state.power || !hasClip(id)) return false;
  if (powerOnPending) {
    powerOnEvent = id;
    return true;
  }
  speak(&id, 1, resume);
  return true;
}

bool powerOff() {
  powerOnPending = false;  // off again before it said "Power on"
  if (!state.announceEvents || quiet || !power::audioReady() || !hasClip("power-off")) return false;
  const char* id = "power-off";
  speak(&id, 1, false);
  return true;
}

void sleepSet(int minutes) {
  const char* id = minutes <= 0 ? "sleep-off" : minutes == 15 ? "sleep-15" : minutes == 30 ? "sleep-30" : minutes == 60 ? "sleep-60" : "sleep-on";
  if (!event(id) && minutes > 0) event("sleep-on");
}

// A volume change is said once the knob or keys have been still for a moment: up or down overall.
static int volFrom = -1;
static uint32_t volAt = 0;

void volumeChanged(int before) {
  if (quiet || !state.announceEvents) return;
  if (volFrom < 0) volFrom = before;
  volAt = millis();
}

static void (*afterFn)() = nullptr;
static uint32_t afterSince = 0;

void afterClips(void (*fn)()) {
  if (!net::clipsPending()) return fn();
  afterFn = fn;
  afterSince = millis();
}

void cancelAfter() { afterFn = nullptr; }

void loop() {
  if (afterFn && (!net::clipsPending() || millis() - afterSince > 15000)) {
    void (*fn)() = afterFn;
    afterFn = nullptr;
    fn();
  }
  if (powerOnPending) {
    powerOnPending = false;
    const char* ids[3];
    int n = 0;
    if (!powerOnQuiet) {
      if (state.announceEvents && hasClip("power-on")) ids[n++] = "power-on";
      const char* m = powerOnMode.length() ? powerOnMode.c_str() : state.announceOnPower ? currentMode() : "";
      if (state.announce && *m) ids[n++] = m;
      if (powerOnEvent.length()) ids[n++] = powerOnEvent.c_str();
    }
    speak(ids, n, true);  // the source has started already, unheard while the amp settles: again after
  }
  if (volFrom >= 0 && millis() - volAt > 900) {
    int from = volFrom;
    volFrom = -1;
    if (state.volume != from) event(state.volume > from ? "vol-up" : "vol-down");
  }
}

void preview(const char* id) {
  if (validId(id)) speak(&id, 1, true);
}

void alert(const char* clipId, int volume) {
  if (!netlink::up()) return;
  fx::setStaticGain(1.0f);
  if (!power::audioReady()) net::post(net::JobType::AwaitAudio, "", 8000);  // switched on for it: the amp settles first
  net::post(net::JobType::Mute, "", 1);  // as speak(): what's playing stays unheard
  net::post(net::JobType::HoldVolume, "", volume);  // its own volume (the listening volume comes back after)
  net::post(net::JobType::AlertClip, urlFor("wx-tone").c_str(), 1);
  if (validId(clipId)) net::post(net::JobType::AlertClip, urlFor(clipId).c_str(), 1);
  net::post(net::JobType::HoldVolume, "", -1);
  net::post(net::JobType::Mute, "", state.muted ? 1 : 0);
}

void addStatus(JsonObject o) {
  o["on"] = state.announce;
  o["onPower"] = state.announceOnPower;
  o["events"] = state.announceEvents;
  o["volume"] = state.announceVol;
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
  for (const char* id : EVENTS)
    if (LittleFS.exists(String("/announce/custom/") + id + ".mp3")) custom.add(id);
}

}  // namespace announce
