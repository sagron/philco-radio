#include "matter_bridge.h"

#ifdef SHANTYMAN_MATTER
#include <Matter.h>
#ifndef CONFIG_ESP_MATTER_ENABLE_DATA_MODEL
#error "This Arduino core's prebuilt libraries have no Matter for this chip; the Matter build needs Arduino as an ESP-IDF component (see matter-findings.md)"
#endif

#include "app_state.h"
#include "commands.h"
#include "radio.h"

using shantyman::Band;

namespace matter {

struct Src {
  Source source;
  Band band;
  bool radio;
};
static const Src SOURCES[] = {
    {Source::Radio, Band::FM, true}, {Source::Radio, Band::AM, true}, {Source::Radio, Band::SW, true},
    {Source::Phono, Band::FM, false}, {Source::Bluetooth, Band::FM, false}, {Source::Internet, Band::FM, false},
};
constexpr int N = sizeof SOURCES / sizeof SOURCES[0];

static MatterDimmablePlugin radioEp;  // power and volume
static MatterOnOffPlugin sourceEp[N];
static bool started = false;

static uint8_t level(int vol) { return (uint8_t)(constrain(vol, 0, 100) * 255 / 100); }
static bool isOn(int i) {
  const Src& s = SOURCES[i];
  return state.power && state.source == s.source && (!s.radio || state.band == s.band);
}

void begin() {
  radioEp.begin(state.power, level(state.volume));
  radioEp.onChangeOnOff([](bool on) {
    if (on != state.power) cmd::setPower(on);
    return true;
  });
  radioEp.onChangeLevel([](uint8_t l) {
    int v = (l * 100 + 127) / 255;
    if (!state.power) cmd::setPower(true);
    cmd::setVolume(v);
    return true;
  });
  for (int i = 0; i < N; i++) {
    sourceEp[i].begin(isOn(i));
    sourceEp[i].onChange([i](bool on) {
      const Src& s = SOURCES[i];
      if (on) {
        if (!state.power) cmd::setPower(true);
        if (s.radio) radio::selectBand(s.band);
        else cmd::selectSource(s.source);
      } else if (isOn(i)) {
        cmd::setPower(false);  // turning off the source that's playing turns the radio off
      }
      return true;
    });
  }
  Matter.begin();
  started = true;
  if (!Matter.isDeviceCommissioned()) log_i("Matter pairing code %s", Matter.getManualPairingCode().c_str());
}

// Changes made on the radio (knobs, the app, Alexa through the cloud) show in every Matter home.
void loop(uint32_t now) {
  static uint32_t last = 0;
  if (!started || now - last < 500) return;
  last = now;
  if (radioEp.getOnOff() != state.power) radioEp.setOnOff(state.power);
  if (state.power && radioEp.getLevel() != level(state.volume)) radioEp.setLevel(level(state.volume));
  for (int i = 0; i < N; i++)
    if (sourceEp[i].getOnOff() != isOn(i)) sourceEp[i].setOnOff(isOn(i));
}

void stateJson(JsonObject o) {
  o["on"] = started;
  if (!started) return;
  bool paired = Matter.isDeviceCommissioned();
  o["paired"] = paired;
  if (!paired) {
    o["code"] = Matter.getManualPairingCode();
    o["qr"] = Matter.getOnboardingQRCodeUrl();
  }
}

void forget() {
  if (started) Matter.decommission();
}

}  // namespace matter

#else  // the usual build: no Matter

namespace matter {
void begin() {}
void loop(uint32_t) {}
void stateJson(JsonObject) {}
void forget() {}
}  // namespace matter

#endif
