#include "commands.h"
#include "light_scenes.h"
#include "moods.h"
#include "overrides.h"
#include "ha_links.h"

#include "announce.h"
#include "audio_fx.h"
#include "dial.h"
#include "library.h"
#include "net_task.h"
#include "power.h"
#include "radio.h"

namespace cmd {

// The streamer's mode for the TV input (LinkPlay switchmode names; VERIFY each on the bench).
const char* tvMode() {
  switch (state.tvInput) {
    case 1: return "optical";
    case 2: return "HDMI";
    case 3: return "co-axial";
    case 4: return "line-in2";
    default: return nullptr;
  }
}

static void applySourceToAmp() {
  switch (state.source) {
    case Source::Radio: radio::resume(); break;  // radio::update starts the stream
    case Source::Phono: net::post(net::JobType::SwitchMode, "line-in"); break;
    case Source::Bluetooth: net::post(net::JobType::SwitchMode, "bluetooth"); break;
    case Source::Usb: net::post(net::JobType::SwitchMode, "udisk"); break;
    case Source::Network: net::post(net::JobType::SwitchMode, "wifi"); break;  // DLNA renderer
    case Source::Internet: radio::resume(); break;  // last Internet-tab station (none saved: follow the WiiM app)
    case Source::Tv: if (const char* m = tvMode()) net::post(net::JobType::SwitchMode, m); break;
  }
}

void resumeSource() { applySourceToAmp(); }

static void powerOnSteps(bool forCast) {
  power::on();
  net::setPolling(true);
  fx::applyNow();
  dial::home();
  applySpeakerSetup();
  if (forCast) return;  // the WiiM is already playing it: no announcement, don't switch it away
  announce::powerOn();
  applySourceToAmp();
}

void setPower(bool on) {
  if (state.power == on) return;
  state.power = on;
  state.castWoke = false;
  moods::powerChanging();
  if (lightsShowFor(on)) scenes::changed();  // the lights' on or off look (a mood with power-on then sets its own)
  halinks::moodEnded();  // the last mood's Home Assistant devices that go back off (a mood applying now sets its own after)
  if (on) {
    announce::cancelAfter();  // back on before "Power off" finished: it stays on
    powerOnSteps(false);
  } else {
    state.castFrom = "";
    bool said = announce::powerOff();  // queued ahead of the stop
    net::post(net::JobType::Stop);
    net::setPolling(false);
    // Mutes + opens the sub relay now (after "Power off", if it's said); the outlet waits for the turntable.
    if (said) announce::afterClips([] { power::off(); });
    else power::off();
    dial::park();
    state.pairing = false;
    state.sleepAt = 0;
    state.sleepSet = 0;
  }
  touchState();
}

void setVolume(int v) {
  int cap = state.profile < profiles.size() ? profiles[state.profile].volCap : 100;
  int before = state.volume;
  state.volume = constrain(v, 0, cap);
  if (state.muted && v > 0) {
    announce::Quiet q;  // "Volume up" says enough
    setMute(false);
  }
  if (state.volume != before) announce::volumeChanged(before);
  fx::applyNow();
  touchState();
}

void setMute(bool m) {
  bool changed = state.muted != m;
  state.muted = m;
  // Said: the announcement mutes what's playing first, is heard anyway, and leaves the mute as set.
  bool said = changed && announce::event(m ? "mute-on" : "mute-off");
  if (!said && power::audioReady()) net::post(net::JobType::Mute, "", m ? 1 : 0);
  touchState(false);
}

// Something started playing straight to the WiiM: show it as the streaming source, and turn on
// for it if the radio was off (and allowed to). Nothing is sent to the WiiM, so it keeps playing.
void castStarted(const char* from, bool wake) {
  bool changed = state.castFrom != from || state.source != Source::Network;
  state.castFrom = from;
  state.source = Source::Network;
  state.onStation = false;
  if (wake && !state.power) {
    announce::cancelAfter();
    state.power = true;
    moods::powerChanging();
    if (lightsShowFor(true)) scenes::changed();
    halinks::moodEnded();
    state.castWoke = true;
    powerOnSteps(true);
    changed = true;
  }
  if (changed) touchState();
}
void castEnded() {
  if (state.castFrom.isEmpty()) return;
  state.castFrom = "";
  touchState();
}
void setCastWake(bool on, int offMin) {
  state.castWake = on;
  if (offMin > 0) state.castOffMin = constrain(offMin, 1, 240);
  net::setIdleWatch(on && !state.power);
  touchState();
}

void selectSource(Source s) {
  if (s == Source::Tv && !state.tvInput) return;      // no TV input wired
  if (s == Source::Phono && !state.hasPhono) return;  // no turntable connected
  if (s == Source::Usb && state.usbDrive == 1) {      // looked missing: look again, and play it if it's there now
    library::checkUsb(true);
    return;
  }
  if (!state.power) setPower(true);
  state.castFrom = "";  // picking a source takes over from whatever was cast
  state.castWoke = false;
  if (s != state.source) announce::mode(announce::idForSource(static_cast<int>(s)));
  state.source = s;
  state.onStation = false;
  applySourceToAmp();
  touchState();
}

void setTreble(int v) {
  state.treble = constrain(v, -10, 10);
  state.profileModified = true;
  net::post(net::JobType::Treble, "", state.treble);
  touchState();
}

void setBass(int v) {
  state.bass = constrain(v, -10, 10);
  state.profileModified = true;
  net::post(net::JobType::Bass, "", state.bass);
  touchState();
}

void setSub(bool on) {
  state.subOn = on;  // power::update opens/closes the sub relay from this
  state.profileModified = true;
  net::post(net::JobType::Sub, "", on && state.hasSub ? 1 : 0);
  touchState();
}

void selectProfile(int index, const String& pid) {
  applyProfile((uint8_t)index);
  if (pid.length() && index >= 0 && index < (int)profiles.size()) {
    JsonDocument ov;
    ovr::get(pid, ov);
    JsonObjectConst o = ov["sound"][profiles[index].name];
    if (o["treble"].is<int>()) state.treble = constrain((int)o["treble"], -10, 10);
    if (o["bass"].is<int>()) state.bass = constrain((int)o["bass"], -10, 10);
    if (o["sub"].is<bool>()) state.subOn = o["sub"];
  }
  net::post(net::JobType::Treble, "", state.treble);
  net::post(net::JobType::Bass, "", state.bass);
  net::post(net::JobType::Sub, "", state.subOn && state.hasSub ? 1 : 0);
  fx::applyNow();
}

void saveProfile(const String& pid) {
  if (state.profile >= profiles.size()) return;
  SoundProfile& p = profiles[state.profile];
  if (pid.length()) {  // only what differs from the radio's
    JsonDocument d;
    JsonObject o = d.to<JsonObject>();
    if (state.treble != p.treble) o["treble"] = state.treble;
    if (state.bass != p.bass) o["bass"] = state.bass;
    if (state.subOn != p.subOn) o["sub"] = state.subOn;
    ovr::setItem(pid, "sound", p.name, o);
    state.profileModified = false;
    touchState();
    return;
  }
  p.treble = state.treble;
  p.bass = state.bass;
  p.subOn = state.subOn;
  profilesSave();
  state.profileModified = false;
  touchState();
}

void startPairing() {
  if (!state.power) setPower(true);
  state.pairing = true;
  state.pairingSince = millis();
  announce::event("pairing", false);  // ahead of pairing: the clip takes the amp over
  net::post(net::JobType::PairBluetooth);
  touchState(false);
}

void cancelPairing() {
  state.pairing = false;
  applySourceToAmp();
  touchState(false);
}

void setSleep(int minutes) {
  state.sleepAt = minutes > 0 ? (millis() + (uint32_t)minutes * 60000UL) | 1 : 0;
  state.sleepSet = minutes > 0 ? (uint16_t)minutes : 0;
  touchState(false);
}

static void raw(const String& c) { net::post(net::JobType::Raw, c.c_str()); }

void setBalance(int b) {
  state.balance = constrain(b, -100, 100);
  char buf[32];
  snprintf(buf, sizeof buf, "setChannelBalance:%.2f", state.balance / 100.0f);
  raw(buf);
  touchState();
}

void setChannelMode(int m) {
  state.channelMode = constrain(m, 0, 3);
  raw("setChannelMode:" + String(state.channelMode));
  touchState();
}

void setSubCrossover(int hz) {
  state.subCross = constrain(hz, 30, 250);
  raw("setSubLPF:cross:" + String(state.subCross));
  touchState();
}

void setSubPhase(bool inverted) {
  state.subPhase180 = inverted;
  raw(String("setSubLPF:phase:") + (inverted ? "180" : "0"));
  touchState();
}

void setSubDelay(int ms) {
  state.subDelay = constrain(ms, -200, 200);
  raw("setSubLPF:sub_delay:" + String(state.subDelay));
  touchState();
}

void setBassToMains(bool on) {
  state.bassToMains = on;
  // The amp's flag is inverted: main_filter 1 = low-cut on the mains (bass only to the sub).
  // No sub connected: the mains always get the full range.
  raw(String("setSubLPF:main_filter:") + (on || !state.hasSub ? "0" : "1"));
  touchState();
}

void setRoomOutput(bool on) {
  state.roomOutput = on;
  net::post(net::JobType::Output, "", on ? 1 : 0);
  fx::applyNow();  // fixed volume applies only on the room system
  touchState();
}

void setTvInput(int which) {
  state.tvInput = constrain(which, 0, 4);
  if (!state.tvInput && state.source == Source::Tv) selectSource(Source::Radio);
  else if (state.source == Source::Tv && state.power) applySourceToAmp();
  touchState();
}

void setHasPhono(bool on) {
  state.hasPhono = on;
  if (!on && state.source == Source::Phono) selectSource(Source::Radio);
  touchState();
}

void setHasSub(bool on) {
  state.hasSub = on;
  net::post(net::JobType::Sub, "", state.subOn && on ? 1 : 0);
  setBassToMains(state.bassToMains);  // full range to the mains without a sub
  touchState();
}

void setFixedVolume(bool on) {
  state.fixedVolume = on;
  fx::applyNow();
  touchState();
}

void applySpeakerSetup() {
  setBalance(state.balance);
  setChannelMode(state.channelMode);
  setSubCrossover(state.subCross);
  setSubPhase(state.subPhase180);
  setSubDelay(state.subDelay);
  setBassToMains(state.bassToMains);
  net::post(net::JobType::Output, "", state.roomOutput ? 1 : 0);
}

void trackSkip(int dir) { net::post(dir > 0 ? net::JobType::Next : net::JobType::Prev); }

}  // namespace cmd

namespace cmd {
void playPause() {
  if (state.source == Source::Radio || state.source == Source::Internet || state.source == Source::Phono || state.source == Source::Tv) setMute(!state.muted);
  else net::post(net::JobType::PlayPause);
}
}  // namespace cmd
