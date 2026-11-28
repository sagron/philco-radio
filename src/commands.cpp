#include "commands.h"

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
    case Source::Internet: break;  // started from the WiiM app; we just follow along
  }
}

void setPower(bool on) {
  if (state.power == on) return;
  state.power = on;
  if (on) {
    power::on();
    net::setPolling(true);
    net::setVolume(state.volume);
    dial::home();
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
  net::setVolume(state.volume);
  touchState();
}

void setMute(bool m) {
  state.muted = m;
  if (power::audioReady()) net::post(net::JobType::Mute, "", m ? 1 : 0);
  touchState(false);
}

void selectSource(Source s) {
  if (!state.power) setPower(true);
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
  net::setVolume(state.volume);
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

void trackSkip(int dir) { net::post(dir > 0 ? net::JobType::Next : net::JobType::Prev); }

}  // namespace cmd
