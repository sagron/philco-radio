#include "dial_map.h"

#include <algorithm>

namespace shantyman {

DialMap DialMap::defaults(long travel) {
  DialMap m;
  for (int i = 0; i < BAND_COUNT; i++) {
    const BandInfo& b = BANDS[i];
    m.setPoints(static_cast<Band>(i),
                {{b.minKhz, travel * 5 / 100}, {b.maxKhz, travel * 95 / 100}});
  }
  return m;
}

void DialMap::setPoints(Band band, std::vector<CalPoint> pts) {
  std::sort(pts.begin(), pts.end(),
            [](const CalPoint& a, const CalPoint& b) { return a.khz < b.khz; });
  cal_[static_cast<int>(band)] = std::move(pts);
}

bool DialMap::validPoints(std::vector<CalPoint> pts, long travel) {
  if (pts.size() < 2 || pts.size() > 32) return false;
  std::sort(pts.begin(), pts.end(), [](const CalPoint& a, const CalPoint& b) { return a.khz < b.khz; });
  for (size_t i = 0; i < pts.size(); i++) {
    if (pts[i].steps < 0 || pts[i].steps > travel) return false;
    if (i && (pts[i].khz <= pts[i - 1].khz || pts[i].steps <= pts[i - 1].steps)) return false;
  }
  return true;
}

const std::vector<CalPoint>& DialMap::points(Band band) const {
  return cal_[static_cast<int>(band)];
}

long DialMap::khzToSteps(Band band, uint32_t khz) const {
  const auto& p = points(band);
  if (p.empty()) return 0;
  if (p.size() == 1 || khz <= p.front().khz) return p.front().steps;
  if (khz >= p.back().khz) return p.back().steps;
  for (size_t i = 1; i < p.size(); i++) {
    if (khz <= p[i].khz) {
      const CalPoint& a = p[i - 1];
      const CalPoint& b = p[i];
      double t = double(khz - a.khz) / double(b.khz - a.khz);
      return a.steps + (long)((b.steps - a.steps) * t + (b.steps >= a.steps ? 0.5 : -0.5));
    }
  }
  return p.back().steps;
}

uint32_t DialMap::stepsToKhz(Band band, long steps) const {
  const auto& p = points(band);
  if (p.empty()) return bandInfo(band).minKhz;
  if (p.size() == 1) return p.front().khz;
  // Assumes steps increase with frequency (true for this dial).
  if (steps <= p.front().steps) return p.front().khz;
  if (steps >= p.back().steps) return p.back().khz;
  for (size_t i = 1; i < p.size(); i++) {
    if (steps <= p[i].steps) {
      const CalPoint& a = p[i - 1];
      const CalPoint& b = p[i];
      if (b.steps <= a.steps) return a.khz;  // two points at one position (a table being made)
      double t = double(steps - a.steps) / double(b.steps - a.steps);
      return a.khz + (uint32_t)((b.khz - a.khz) * t + 0.5);
    }
  }
  return p.back().khz;
}

}  // namespace shantyman
