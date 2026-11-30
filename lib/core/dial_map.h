#pragma once
// Frequency <-> pointer position. The printed scales aren't linear, so each band uses a
// piecewise-linear calibration table of (kHz, stepper steps from home) points.
#include <stdint.h>

#include <vector>

#include "bands.h"

namespace shantyman {

struct CalPoint {
  uint32_t khz;
  long steps;
};

class DialMap {
 public:
  // Rough defaults: each scale spans 5%..95% of travel. Replace with measured points.
  static DialMap defaults(long travelSteps);

  void setPoints(Band band, std::vector<CalPoint> points);  // sorted by kHz internally
  const std::vector<CalPoint>& points(Band band) const;

  long khzToSteps(Band band, uint32_t khz) const;
  uint32_t stepsToKhz(Band band, long steps) const;

 private:
  std::vector<CalPoint> cal_[BAND_COUNT];
};

}  // namespace shantyman
