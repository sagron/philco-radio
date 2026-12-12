#include "outage.h"

#include <Adafruit_INA219.h>
#include <Wire.h>

#include "app_state.h"
#include "audio_fx.h"
#include "board_audio.h"
#include "commands.h"
#include "config.h"
#include "dial.h"
#include "inputs.h"
#include "knobs.h"
#include "lights.h"
#include "local_stations.h"
#include "logbuf.h"
#include "net_task.h"
#include "power.h"
#include "settings.h"
#include "tuner.h"
#include "wxalerts.h"
#include "wxwatch.h"

using shantyman::LightStep;
using shantyman::OutageLight;

namespace outage {

static const char* FILE_PATH = "/outage.json";

struct Config {
  bool fitted = false;      // the cabinet battery and its wiring are in
  uint16_t wh = 40;         // the battery's usable watt-hours (about 80% of a mini UPS's rating)
  OutageLight light = OutageLight::Always;
  uint8_t level = 20;       // the emergency light, % of full warm white on the back-wall glow
  bool locator = true;      // a faint blink every 10 s while the light is off
  bool amp = false;         // a PAM8302 for AM/FM on the battery (switched by MCP_OUTAGE_AMP)
};
static Config cfg;

static Adafruit_INA219 meterChip(INA219_BATTERY_ADDR);
static bool meterOk = false;
static shantyman::BatteryMeter meter;
static shantyman::MainsWatch mains;
static bool out = false, mcpWarned = false;
static uint32_t outSince = 0, lastMeter = 0, resumeBy = 0;
static float usedAtStart = 0, wattsNow = 0;
static int lightUser = -1;  // -1: as set in Setup; 0/1: turned off or on by hand during this outage
static bool darkNow = true;
static uint32_t lastDarkCheck = 0;
static bool ampWritten = false, ampLevel = false;

static void toJson(JsonObject o) {
  o["fitted"] = cfg.fitted;
  o["wh"] = cfg.wh;
  o["light"] = (int)cfg.light;
  o["level"] = cfg.level;
  o["locator"] = cfg.locator;
  o["amp"] = cfg.amp;
}

static bool fromJson(JsonVariantConst in, Config& c, String& err) {
  if (!in.is<JsonObjectConst>()) return err = "Nothing to set.", false;
  if (in["fitted"].is<bool>()) c.fitted = in["fitted"];
  if (!in["wh"].isNull()) {
    int wh = in["wh"] | 0;
    if (wh < 5 || wh > 2000) return err = "The battery's usable size is 5 to 2000 Wh.", false;
    c.wh = wh;
  }
  if (!in["light"].isNull()) {
    int l = in["light"] | -1;
    if (l < 0 || l > 2) return err = "The emergency light is off, after dark or always.", false;
    c.light = (OutageLight)l;
  }
  if (!in["level"].isNull()) {
    int l = in["level"] | 0;
    if (l < 5 || l > 60) return err = "The emergency light's level is 5 to 60%.", false;
    c.level = l;
  }
  if (in["locator"].is<bool>()) c.locator = in["locator"];
  if (in["amp"].is<bool>()) c.amp = in["amp"];
  return true;
}

static void save() {
  JsonDocument d;
  toJson(d.to<JsonObject>());
  settings::saveJson(FILE_PATH, d);
}

static void findMeter() {
  if (!cfg.fitted || meterOk) return;
  meterOk = meterChip.begin(&Wire);
  if (meterOk) log_i("outage: battery meter found (INA219 at 0x%02X)", INA219_BATTERY_ADDR);
  else log_w("outage: no battery meter at 0x%02X; the time left is estimated", INA219_BATTERY_ADDR);
}

// The mains pin as the expander last read it; false if the expander isn't there (then never "out":
// with no way to tell, the radio carries on as if the mains were in).
static bool mainsPresent(bool& known) {
  uint16_t bits = 0;
  known = inputs::expanderBits(bits);
  if (!known && !mcpWarned && cfg.fitted) {
    mcpWarned = true;
    log_w("outage: no I/O expander, so the mains can't be watched");
  }
  return !known || (bits & (1u << MCP_MAINS_SENSE));
}

static bool lightWanted() {
  if (lightUser >= 0) return lightUser == 1;
  switch (cfg.light) {
    case OutageLight::Off: return false;
    case OutageLight::Always: return true;
    case OutageLight::AfterDark: return darkNow;
  }
  return true;
}

static void setAmp(bool on) {
  if (!cfg.amp) on = false;
  if (ampWritten && on == ampLevel) return;
  if (!cfg.amp && !ampWritten) return;  // never fitted: leave the pin as inputs.cpp set it (low)
  inputs::expanderWrite(MCP_OUTAGE_AMP, on);
  ampWritten = true;
  ampLevel = on;
}

static void enter(uint32_t now) {
  out = true;
  outSince = now ? now : 1;
  usedAtStart = meter.usedWh();
  lightUser = -1;
  lastDarkCheck = 0;  // look again now
  resumeBy = 0;
  // The WiiM, the knobs and the dial motor are dark: stop talking to them, and drive the outputs
  // into them low (they'd otherwise feed the unpowered parts through their inputs).
  net::setAmpAway(true);
  knobs::suspend(true);
  dial::suspend(true);
  power::setOutage(true);
  tuner::applyRoute();
  wxalerts::outageChanged(true);
  int mins = meter.minutesLeft();
  log_event("Power cut: on the cabinet battery (%.0f%% left%s)", meter.fractionLeft() * 100,
            mins >= 0 ? (String(", about ") + String(mins / 60.0f, 1) + " h at the recent draw").c_str() : "");
  touchState(false);
}

static void leave(uint32_t now) {
  out = false;
  uint32_t mins = (now - outSince) / 60000;
  log_event("Power back after %u min (%.1f Wh used, %.0f%% left)", (unsigned)mins, meter.usedWh() - usedAtStart,
            meter.fractionLeft() * 100);
  setAmp(false);
  net::setAmpAway(false);
  knobs::suspend(false);
  dial::suspend(false);  // it homes again: steps may have been lost as the motor's supply went
  power::setOutage(false);
  tuner::applyRoute();
  wxalerts::outageChanged(false);  // a broadcast that's playing moves back to the WiiM
  boardaudio::stop();
  // A radio that was on picks up where it was once the WiiM has started (about half a minute).
  resumeBy = state.power ? (now + 3UL * 60 * 1000) | 1 : 0;
  touchState(false);
}

void begin() {
  boardaudio::probe();
  JsonDocument d;
  String err;
  if (!settings::loadJson(FILE_PATH, d)) fromJson(d.as<JsonVariantConst>(), cfg, err);
  meter.setUsableWh(cfg.wh);
  if (!cfg.fitted) return;
  inputs::reserveExpander(MCP_MAINS_SENSE);
  findMeter();
  // Started on the battery (a power cut while it was off, or a restart during one): out at once.
  uint16_t bits = 0;
  if (inputs::readExpanderNow(bits)) {
    bool present = bits & (1u << MCP_MAINS_SENSE);
    mains.reset(present);
    if (!present) enter(millis());
  }
}

void loop(uint32_t now) {
  if (!cfg.fitted) {
    if (out) leave(now);
    return;
  }
  bool known;
  bool present = mainsPresent(known);
  if (mains.update(present, now)) {
    if (mains.out()) enter(now);
    else leave(now);
  }
  // The meter, once a second: watts from the INA219, or an estimate (the core's usual draw, the
  // strip's current through the 5 V converter, the speaker while it plays).
  if (now - lastMeter >= 1000) {
    uint32_t dt = lastMeter ? now - lastMeter : 1000;
    lastMeter = now;
    float w = -1;
    if (meterOk) {
      float v = meterChip.getBusVoltage_V(), ma = meterChip.getCurrent_mA();
      if (v > 5 && v < 30 && ma > -100 && ma < 5000) w = v * (ma > 0 ? ma : 0) / 1000.0f;
    }
    if (w < 0) w = 2.5f + lights::stripMa() * 5.0f / 0.85f / 1000.0f + (boardaudio::playing() ? 0.4f : 0.0f);
    wattsNow = w;
    meter.add(w, dt, out);
    static LightStep lastStep = LightStep::Full;
    LightStep st = shantyman::lightStep(meter.fractionLeft());
    if (out && st != lastStep) {
      log_event("Power cut: the battery is down to %.0f%%, emergency light %s", meter.fractionLeft() * 100,
                shantyman::lightStepName(st));
      touchState(false);
    }
    lastStep = st;
    static uint32_t lastPush = 0;
    if (out && now - lastPush >= 60000) {  // the time left on the screens, once a minute
      lastPush = now;
      touchState(false);
    }
  }
  // After dark or not, once a minute. No clock or no place: dark (better a light that isn't needed
  // than a dark room).
  if (out && (!lastDarkCheck || now - lastDarkCheck >= 60000)) {
    lastDarkCheck = now | 1;
    double lat, lon;
    String label, cc;
    time_t t = time(nullptr);
    darkNow = t < 1700000000 || !local::systemLocation(lat, lon, label, cc) || shantyman::afterDark(lat, lon, (int64_t)t);
  }
  // AM/FM on the battery, if the little amp is fitted: on while the radio plays a band.
  setAmp(out && state.power && state.source == Source::Radio);
  // Back on the mains with the radio on: send it what was playing once the WiiM answers.
  if (resumeBy) {
    if (net::lastStatus().valid) {
      resumeBy = 0;
      cmd::applySpeakerSetup();
      fx::applyNow();
      cmd::resumeSource();
      log_i("outage: the WiiM's back, playing the radio's source again");
    } else if ((int32_t)(now - resumeBy) >= 0) {
      resumeBy = 0;
      log_w("outage: the WiiM hasn't answered since the power came back");
    }
  }
}

bool fitted() { return cfg.fitted; }
bool active() { return out; }

shantyman::OutageScene scene() {
  return shantyman::outageScene(cfg.level / 100.0f, lightWanted(), shantyman::lightStep(meter.fractionLeft()));
}
bool lowBattery() { return out && meter.fractionLeft() <= 0.25f; }
bool locator() { return cfg.locator; }

void setLight(int on) {
  if (!out) return;
  bool now = lightWanted();
  lightUser = on < 0 ? !now : on ? 1 : 0;
  log_i("outage: emergency light %s by hand", lightUser ? "on" : "off");
  touchState(false);
}

void keyTap() {
  if (boardaudio::playing()) {  // only an alert plays on the board's speaker
    wxalerts::silence();
    return;
  }
  setLight(-1);
}

void addState(JsonObject d) {
  if (!cfg.fitted) return;
  JsonObject m = d["mains"].to<JsonObject>();
  m["out"] = out;
  if (out) {
    m["mins"] = (millis() - outSince) / 60000;
    m["light"] = lightWanted();
    m["step"] = shantyman::lightStepName(shantyman::lightStep(meter.fractionLeft()));
  }
  m["pct"] = (int)(meter.fractionLeft() * 100 + 0.5f);
  m["left"] = meter.minutesLeft();
  m["w"] = roundf(wattsNow * 10) / 10;
  m["meter"] = meterOk;
  bool dial, glow;
  lights::emergencyLights(dial, glow);
  m["lamp"] = dial || glow;  // there's an emergency light to turn on or off
}

void addConfig(JsonObject o) {
  toJson(o);
  // What this radio has, so the app says only what it will do.
  o["meter"] = meterOk;
  o["mcp"] = inputs::ok();                                    // keys, and the mains sense
  o["speaker"] = boardaudio::present();                       // its own speaker for alerts
  o["wx"] = wxwatch::active() == wxwatch::Source::Chip;       // the live broadcast reaches that speaker
  o["radio"] = tuner::fitted();                               // AM/FM, for the optional radio speaker
  bool dial, glow;
  lights::emergencyLights(dial, glow);
  o["dial"] = dial;
  o["glow"] = glow;
}

bool setConfig(JsonVariantConst in, String& err) {
  Config c = cfg;
  if (!fromJson(in, c, err)) return false;
  bool wasFitted = cfg.fitted, ampWas = cfg.amp;
  cfg = c;
  meter.setUsableWh(cfg.wh);
  if (cfg.fitted && !wasFitted) {
    inputs::reserveExpander(MCP_MAINS_SENSE);
    findMeter();
    bool known;
    mains.reset(mainsPresent(known));
  }
  if (ampWas && !cfg.amp) {  // un-ticked: switch it off on the way out
    inputs::expanderWrite(MCP_OUTAGE_AMP, false);
    ampLevel = false;
  }
  save();
  touchState(false);
  return true;
}

}  // namespace outage
