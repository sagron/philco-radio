#include "commands.h"

#include "announce.h"
#include "audio_fx.h"
#include "dial.h"
#include "net_task.h"
#include "power.h"
#include "radio.h"

namespace cmd {

static void applySourceToAmp() {
  switch (state.source) {
    case Source::Radio: radio::resume(); break;  // radio::update starts the stream
    case Source::Phono: net::post(net::JobType::SwitchMode, "line-in"); break;
    case Source::Bluetooth: net::post(net::JobType::SwitchMode, "bluetooth"); break;
    case Source::Usb: net::post(net::JobType::SwitchMode, "udisk"); break;
    case Source::Network: net::post(net::JobType::SwitchMode, "wifi"); break;  // DLNA renderer
    case Source::Internet: radio::resume(); break;  // last Internet-tab station (none saved: follow the WiiM app)
  }
}

void setPower(bool on) {
  if (state.power == on) return;
  state.power = on;
  if (on) {
    power::on();
    net::setPolling(true);
    fx::applyNow();
    dial::home();
    applySpeakerSetup();
    announce::powerOn();
    applySourceToAmp();
  } else {
    net::post(net::JobType::Stop);
    net::setPolling(false);
    power::off();  // mutes + opens sub relay now; outlet waits for the turntable
    dial::park();
    state.pairing = false;
    state.sleepAt = 0;
    state.sleepSet = 0;
  }
  touchState();
}

void setVolume(int v) {
  int cap = state.profile < profiles.size() ? profiles[state.profile].volCap : 100;
  state.volume = constrain(v, 0, cap);
  if (state.muted && v > 0) setMute(false);
  fx::applyNow();
  touchState();
}

void setMute(bool m) {
  state.muted = m;
  if (power::audioReady()) net::post(net::JobType::Mute, "", m ? 1 : 0);
  touchState(false);
}

void selectSource(Source s) {
  if (!state.power) setPower(true);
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
  net::post(net::JobType::Sub, "", on ? 1 : 0);
  touchState();
}

void selectProfile(int index) {
  applyProfile((uint8_t)index);
  net::post(net::JobType::Treble, "", state.treble);
  net::post(net::JobType::Bass, "", state.bass);
  net::post(net::JobType::Sub, "", state.subOn ? 1 : 0);
  fx::applyNow();
}

void saveProfile() {
  if (state.profile >= profiles.size()) return;
  SoundProfile& p = profiles[state.profile];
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
  raw(String("setSubLPF:main_filter:") + (on ? "0" : "1"));
  touchState();
}

void setRoomOutput(bool on) {
  state.roomOutput = on;
  net::post(net::JobType::Output, "", on ? 1 : 0);
  fx::applyNow();  // fixed volume applies only on the room system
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
