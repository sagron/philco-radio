#include "station_table.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

namespace philco {

bool TimeWindow::contains(int m, int wday) const {
  auto day = [&](int d) { return wday < 0 || days == ALL_DAYS || (days >> ((d + 7) % 7) & 1); };
  if (startMin == endMin) return day(wday);  // 24 h
  if (startMin < endMin) return m >= startMin && m < endMin && day(wday);
  if (m >= startMin) return day(wday);     // evening part: started today
  if (m < endMin) return day(wday - 1);    // after midnight: started yesterday
  return false;
}

bool Station::onAirAt(int utcMinute, int utcWday) const {
  if (windows.empty() || utcMinute < 0) return true;
  for (const auto& w : windows)
    if (w.contains(utcMinute, utcWday)) return true;
  return false;
}

static const char* const DAY_NAMES[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};

// Day token -> weekday (0 = Sunday), or -1.
static int dayToken(const std::string& t) {
  if (t.size() == 1 && t[0] >= '1' && t[0] <= '7') return (t[0] - '0') % 7;  // 7 = Sunday
  if (t.size() < 2) return -1;
  char a = (char)toupper((unsigned char)t[0]), b = (char)tolower((unsigned char)t[1]);
  for (int d = 0; d < 7; d++)
    if (DAY_NAMES[d][0] == a && DAY_NAMES[d][1] == b) {
      // allow "Mon", "Monday" but not arbitrary words starting with "Mo"
      static const char* const FULL[7] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};
      for (size_t i = 2; i < t.size(); i++)
        if (i >= strlen(FULL[d]) || tolower((unsigned char)t[i]) != FULL[d][i]) return -1;
      return d;
    }
  return -1;
}

uint8_t parseDays(const std::string& in) {
  std::string s;
  for (char c : in)
    if (c != ' ' && c != '\t' && c != '\r') s += c;
  if (s.empty()) return ALL_DAYS;
  // Bare digit run like "1245" or "67"
  bool digits = true;
  for (char c : s) digits &= c >= '1' && c <= '7';
  if (digits && s.size() > 1) {
    uint8_t m = 0;
    for (char c : s) m |= 1 << ((c - '0') % 7);
    return m;
  }
  uint8_t mask = 0;
  size_t i = 0;
  while (i <= s.size()) {
    size_t j = s.find_first_of(",/", i);
    if (j == std::string::npos) j = s.size();
    std::string part = s.substr(i, j - i);
    i = j + 1;
    if (part.empty()) continue;
    size_t dash = part.find('-');
    if (dash == std::string::npos) {
      int d = dayToken(part);
      if (d < 0) return ALL_DAYS;
      mask |= 1 << d;
    } else {
      int a = dayToken(part.substr(0, dash)), b = dayToken(part.substr(dash + 1));
      if (a < 0 || b < 0) return ALL_DAYS;
      for (int d = a;; d = (d + 1) % 7) {  // wraps: "Fr-Mo"
        mask |= 1 << d;
        if (d == b) break;
      }
    }
  }
  return mask ? mask : ALL_DAYS;
}

std::string formatDays(uint8_t mask) {
  mask &= ALL_DAYS;
  if (mask == ALL_DAYS || mask == 0) return "";
  // Walk Monday..Sunday so "Sa,Su" and "Mo-Fr" read naturally.
  static const int order[7] = {1, 2, 3, 4, 5, 6, 0};
  std::string out;
  for (int i = 0; i < 7;) {
    if (!(mask >> order[i] & 1)) {
      i++;
      continue;
    }
    int j = i;
    while (j + 1 < 7 && (mask >> order[j + 1] & 1)) j++;
    if (!out.empty()) out += ",";
    out += DAY_NAMES[order[i]];
    if (j - i >= 2) out += std::string("-") + DAY_NAMES[order[j]];
    else if (j == i + 1) out += std::string(",") + DAY_NAMES[order[j]];
    i = j + 1;
  }
  return out;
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

const Station* StationTable::find(Band band, uint32_t khz, int utcMinute, int utcWday) const {
  const Station* best = nullptr;
  uint32_t bestDist = bandInfo(band).snapKhz + 1;
  for (const auto& s : stations) {
    if (s.band != band || !s.onAirAt(utcMinute, utcWday)) continue;
    uint32_t d = absDiff(s.khz, khz);
    if (d < bestDist) {
      best = &s;
      bestDist = d;
    }
  }
  return best;
}

const Station* StationTable::next(Band band, uint32_t khz, int utcMinute, int dir, int utcWday) const {
  const Station* candidate = nullptr;  // closest in the requested direction
  const Station* wrap = nullptr;       // furthest the other way (for wrap-around)
  for (const auto& s : stations) {
    if (s.band != band || !s.onAirAt(utcMinute, utcWday)) continue;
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

}  // namespace philco
