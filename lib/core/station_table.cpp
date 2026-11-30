#include "station_table.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

namespace shantyman {

bool TimeWindow::contains(int m, int32_t day) const {
  if (days.kind == DaySpec::Never) return false;
  int32_t started = day;  // UTC day this slot began
  if (startMin == endMin) {
    // 24 h
  } else if (startMin < endMin) {
    if (m < startMin || m >= endMin) return false;
  } else {
    if (m < startMin && m >= endMin) return false;
    if (m < endMin && day != NO_DAY) started = day - 1;  // after midnight: began yesterday
  }
  if (day == NO_DAY) return true;
  if (dateFrom != NO_DAY && started < dateFrom) return false;
  if (dateTo != NO_DAY && started > dateTo) return false;
  return days.matches(started);
}

bool Station::onAirAt(int utcMinute, int32_t utcDay) const {
  if (windows.empty() || utcMinute < 0) return true;
  for (const auto& w : windows)
    if (w.contains(utcMinute, utcDay)) return true;
  return false;
}

int parseHHMM(const std::string& s) {
  size_t colon = s.find(':');
  if (colon == std::string::npos || colon == 0 || colon + 1 >= s.size()) return -1;
  for (size_t i = 0; i < s.size(); i++)
    if (i != colon && (s[i] < '0' || s[i] > '9')) return -1;
  int h = atoi(s.substr(0, colon).c_str());
  int m = atoi(s.substr(colon + 1).c_str());
  if (h == 24 && m == 0) return 0;  // "24:00" == midnight
  if (h < 0 || h > 23 || m < 0 || m > 59) return -1;
  return h * 60 + m;
}

static uint32_t absDiff(uint32_t a, uint32_t b) { return a > b ? a - b : b - a; }

const Station* StationTable::find(Band band, uint32_t khz, int utcMinute, int32_t utcDay) const {
  const Station* best = nullptr;
  uint32_t bestDist = bandInfo(band).snapKhz + 1;
  for (const auto& s : stations) {
    if (s.band != band || !s.onAirAt(utcMinute, utcDay)) continue;
    uint32_t d = absDiff(s.khz, khz);
    if (d < bestDist) {
      best = &s;
      bestDist = d;
    }
  }
  return best;
}

const Station* StationTable::next(Band band, uint32_t khz, int utcMinute, int dir, int32_t utcDay) const {
  const Station* candidate = nullptr;  // closest in the requested direction
  const Station* wrap = nullptr;       // furthest the other way (for wrap-around)
  for (const auto& s : stations) {
    if (s.band != band || !s.onAirAt(utcMinute, utcDay)) continue;
    if (dir >= 0) {
      if (s.khz > khz && (!candidate || s.khz < candidate->khz)) candidate = &s;
      if (!wrap || s.khz < wrap->khz) wrap = &s;
    } else {
      if (s.khz < khz && (!candidate || s.khz > candidate->khz)) candidate = &s;
      if (!wrap || s.khz > wrap->khz) wrap = &s;
    }
  }
  return candidate ? candidate : wrap;
}

size_t StationTable::countOnBand(Band band) const {
  size_t n = 0;
  for (const auto& s : stations)
    if (s.band == band) n++;
  return n;
}

}  // namespace shantyman
