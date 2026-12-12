#pragma once
// Power-outage mode (Stage 2.5): the logic, free of the hardware, so it can be tested on a computer.
// The cabinet battery (a LiFePO4 mini UPS) runs the radio's core: the controller, both receivers,
// the I/O expander and the LED strip (switched over by a relay). src/outage.cpp reads the mains
// sense and the battery meter and acts on what's here.
#include <cstdint>

namespace shantyman {

// Mains present or not, from the main 5 V through a divider into the I/O expander. Out once the pin
// has read low for 2 s (a brown-out or a relay chattering doesn't count); back once it has read
// high for 10 s (the main converter, the WiiM and the knob controllers are up again by then).
class MainsWatch {
 public:
  static constexpr uint32_t OUT_AFTER_MS = 2000;
  static constexpr uint32_t BACK_AFTER_MS = 10000;
  // Start in a known state (at start-up: what the pin reads then, no waiting).
  void reset(bool present) { out_ = !present; pendingSince_ = 0; }
  // Feed the pin's reading; true when out() changed.
  bool update(bool present, uint32_t now);
  bool out() const { return out_; }

 private:
  bool out_ = false;
  uint32_t pendingSince_ = 0;  // when the reading first disagreed with out_ (0: it agrees)
};

// The battery, counted in watt-hours from its output (an INA219 on the UPS's 12 V), against the
// usable size set in Setup. A mini UPS charges itself; it's taken as full at the start of the first
// outage and refills at about a fifth of its size an hour on mains (most take 4-6 hours).
class BatteryMeter {
 public:
  // Watts drawn now, over dtMs since the last call; onBattery: the mains is out.
  void add(float watts, uint32_t dtMs, bool onBattery);
  void setUsableWh(float wh) { usableWh_ = wh > 1 ? wh : 1; }
  float usableWh() const { return usableWh_; }
  float usedWh() const { return usedWh_; }
  float averageW() const { return avgW_; }
  // 0..1 of the usable size left.
  float fractionLeft() const;
  // Minutes left at the recent average draw; -1 before there's an average.
  int minutesLeft() const;
  void setUsedWh(float wh) { usedWh_ = wh < 0 ? 0 : wh > usableWh_ ? usableWh_ : wh; }

 private:
  float usableWh_ = 40;
  float usedWh_ = 0;
  float avgW_ = 0;  // a 5-minute average
};

// How much light the battery can spare (the emergency light steps down as it runs low).
enum class LightStep : uint8_t {
  Full,   // more than half left: the emergency level
  Half,   // a quarter to a half: half of it
  Night,  // a tenth to a quarter: the dial only, very dim
  Off,    // under a tenth: dark; the receivers and alerts carry on to the end
};
LightStep lightStep(float fractionLeft);
const char* lightStepName(LightStep s);

// When the emergency light comes on by itself.
enum class OutageLight : uint8_t { Off = 0, AfterDark = 1, Always = 2 };

// The sun's height above the horizon, in degrees, at a place and moment (UTC seconds). Good to a
// fraction of a degree, which is plenty for "is it dark yet".
double sunElevation(double lat, double lon, int64_t unixTime);
// After sunset and before sunrise (the sun's upper edge below the horizon, with refraction).
bool afterDark(double lat, double lon, int64_t unixTime);

// The emergency scene's levels (0..1 of full white) for the dial and the back-wall glow.
struct OutageScene {
  float dial = 0;
  float back = 0;
};
// level: the emergency level from Setup (0..1, about 0.2); on: the light is on; step: from the battery.
OutageScene outageScene(float level, bool on, LightStep step);

// Cues while the battery runs low or the light is off (0..1 brightness envelopes, now in ms):
// one slow breath (3 s) on the dial each minute, and a faint locator blink (0.15 s) every 10 s.
float lowBatteryBreath(uint32_t now);
bool locatorBlink(uint32_t now);

}  // namespace shantyman
