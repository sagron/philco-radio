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

  // A saved table that makes sense: 2 to 32 points, both kHz and steps rising, steps within the
  // pointer's travel. (One that doesn't is left out and the band keeps its defaults.)
  static bool validPoints(std::vector<CalPoint> points, long travelSteps);

  long khzToSteps(Band band, uint32_t khz) const;
  uint32_t stepsToKhz(Band band, long steps) const;

 private:
  std::vector<CalPoint> cal_[BAND_COUNT];
};

}  // namespace shantyman
