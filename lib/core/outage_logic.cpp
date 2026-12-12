#include "outage_logic.h"

#include <cmath>

namespace shantyman {

bool MainsWatch::update(bool present, uint32_t now) {
  if (present != out_) {  // the reading agrees with the state (present while in, absent while out)
    pendingSince_ = 0;
    return false;
  }
  if (!pendingSince_) {
    pendingSince_ = now ? now : 1;
    return false;
  }
  if (now - pendingSince_ < (out_ ? BACK_AFTER_MS : OUT_AFTER_MS)) return false;
  out_ = !out_;
  pendingSince_ = 0;
  return true;
}

void BatteryMeter::add(float watts, uint32_t dtMs, bool onBattery) {
  if (dtMs == 0 || !(watts >= 0) || watts > 200) return;  // a bad reading (NaN, nonsense) counts for nothing
  if (dtMs > 60000) dtMs = 60000;                         // a stalled loop isn't an hour on battery
  float hours = dtMs / 3600000.0f;
  if (onBattery) {
    usedWh_ += watts * hours;
  } else {
    usedWh_ -= usableWh_ / 5.0f * hours;  // recharging
  }
  if (usedWh_ < 0) usedWh_ = 0;
  if (usedWh_ > usableWh_) usedWh_ = usableWh_;
  // The average: a 5-minute time constant, started at the first reading.
  float k = dtMs / 300000.0f;
  if (k > 1) k = 1;
  avgW_ = avgW_ <= 0 ? watts : avgW_ + (watts - avgW_) * k;
}

float BatteryMeter::fractionLeft() const {
  float f = (usableWh_ - usedWh_) / usableWh_;
  return f < 0 ? 0 : f > 1 ? 1 : f;
}

int BatteryMeter::minutesLeft() const {
  if (avgW_ < 0.05f) return -1;
  float left = usableWh_ - usedWh_;
  if (left <= 0) return 0;
  float m = left / avgW_ * 60.0f;
  return m > 60000 ? 60000 : (int)(m + 0.5f);
}

LightStep lightStep(float f) {
  if (f > 0.50f) return LightStep::Full;
  if (f > 0.25f) return LightStep::Half;
  if (f > 0.10f) return LightStep::Night;
  return LightStep::Off;
}

const char* lightStepName(LightStep s) {
  switch (s) {
    case LightStep::Full: return "full";
    case LightStep::Half: return "half";
    case LightStep::Night: return "night";
    case LightStep::Off: return "off";
  }
  return "";
}

static constexpr double PI_D = 3.14159265358979323846;
static double rad(double d) { return d * PI_D / 180.0; }
static double deg(double r) { return r * 180.0 / PI_D; }

double sunElevation(double lat, double lon, int64_t t) {
  // Days since J2000.0 (2000-01-01 12:00 UTC), then the Astronomical Almanac's low-precision sun.
  double n = (double)t / 86400.0 + 2440587.5 - 2451545.0;
  double L = std::fmod(280.460 + 0.9856474 * n, 360.0);
  double g = rad(std::fmod(357.528 + 0.9856003 * n, 360.0));
  double lambda = rad(L + 1.915 * std::sin(g) + 0.020 * std::sin(2 * g));
  double eps = rad(23.439 - 0.0000004 * n);
  double ra = std::atan2(std::cos(eps) * std::sin(lambda), std::cos(lambda));
  double dec = std::asin(std::sin(eps) * std::sin(lambda));
  double gmstHours = std::fmod(18.697374558 + 24.06570982441908 * n, 24.0);
  double ha = rad(gmstHours * 15.0 + lon) - ra;
  double s = std::sin(rad(lat)) * std::sin(dec) + std::cos(rad(lat)) * std::cos(dec) * std::cos(ha);
  if (s > 1) s = 1;
  if (s < -1) s = -1;
  return deg(std::asin(s));
}

bool afterDark(double lat, double lon, int64_t t) { return sunElevation(lat, lon, t) < -0.833; }

OutageScene outageScene(float level, bool on, LightStep step) {
  OutageScene s;
  if (!on || level <= 0) return s;
  if (level > 1) level = 1;
  // The back-wall glow lights the room off the wall; the dial just shows the radio is alive, at a
  // quarter of that (never below a glimmer).
  float dial = level / 4 < 0.02f ? 0.02f : level / 4;
  switch (step) {
    case LightStep::Full: s.back = level; s.dial = dial; break;
    case LightStep::Half: s.back = level / 2; s.dial = dial; break;
    case LightStep::Night: s.dial = dial / 2 < 0.02f ? 0.02f : dial / 2; break;
    case LightStep::Off: break;
  }
  return s;
}

float lowBatteryBreath(uint32_t now) {
  uint32_t ph = now % 60000;
  if (ph >= 3000) return 0;
  return 0.5f - 0.5f * std::cos(ph / 3000.0f * 2.0f * (float)PI_D);
}

bool locatorBlink(uint32_t now) { return now % 10000 < 150; }

}  // namespace shantyman
