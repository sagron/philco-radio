#include "eibi.h"

#include <stdio.h>
#include <stdlib.h>

#include <vector>

namespace shantyman {

int dayOfWeek(int y, int m, int d) {
  static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};  // Sakamoto
  if (m < 3) y -= 1;
  return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

int lastSunday(int y, int m) {
  int last = 31;  // March and October both have 31 days; general case below
  static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  last = days[m - 1];
  if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) last = 29;
  return last - dayOfWeek(y, m, last);
}

std::string eibiSeason(int y, int m, int d) {
  bool afterA = m > 3 || (m == 3 && d >= lastSunday(y, 3));
  bool afterB = m > 10 || (m == 10 && d >= lastSunday(y, 10));
  char buf[16];
  if (afterB) snprintf(buf, sizeof buf, "b%02d", y % 100);
  else if (afterA) snprintf(buf, sizeof buf, "a%02d", y % 100);
  else snprintf(buf, sizeof buf, "b%02d", (y - 1 + 100) % 100);  // Jan-Mar: last year's B
  return buf;
}

static std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

static int hhmm(const std::string& s, size_t pos) {
  for (size_t i = pos; i < pos + 4; i++)
    if (s[i] < '0' || s[i] > '9') return -1;
  int h = (s[pos] - '0') * 10 + (s[pos + 1] - '0');
  int m = (s[pos + 2] - '0') * 10 + (s[pos + 3] - '0');
  if (m > 59 || h > 24 || (h == 24 && m != 0)) return -1;
  return h * 60 + m;
}

bool parseEibiLine(const std::string& line, EibiRow& out) {
  std::vector<std::string> c;
  size_t start = 0;
  while (c.size() < 11) {
    size_t semi = line.find(';', start);
    c.push_back(trim(line.substr(start, semi == std::string::npos ? std::string::npos : semi - start)));
    if (semi == std::string::npos) break;
    start = semi + 1;
  }
  if (c.size() < 7 || c[0].empty() || c[4].empty()) return false;
  char* end = nullptr;
  double khz = strtod(c[0].c_str(), &end);
  if (end == c[0].c_str() || khz <= 0) return false;  // header ("kHz") or junk
  const std::string& t = c[1];
  if (t.size() != 9 || t[4] != '-') return false;
  int a = hhmm(t, 0), b = hhmm(t, 5);
  if (a < 0 || b < 0) return false;
  out.khz = (uint32_t)(khz + 0.5);
  out.startMin = (uint16_t)a;
  out.endMin = (uint16_t)b;
  out.days = c[2];
  out.station = latin1ToUtf8(c[4]);
  out.lang = c[5];
  out.target = latin1ToUtf8(c[6]);
  out.persistence = c.size() > 8 ? atoi(c[8].c_str()) : 0;
  out.startDate = c.size() > 9 ? c[9] : "";
  out.stopDate = c.size() > 10 ? c[10] : "";
  out.dateFrom = out.dateTo = NO_DAY;
  return true;
}

int32_t seasonFirstDay(const std::string& season) {
  if (season.size() != 3) return NO_DAY;
  int y = 2000 + atoi(season.c_str() + 1), m = season[0] == 'a' ? 3 : 10;
  return daysFromCivil(y, m, lastSunday(y, m));
}

int32_t seasonLastDay(const std::string& season) {
  if (season.size() != 3) return NO_DAY;
  int y = 2000 + atoi(season.c_str() + 1);
  if (season[0] == 'a') return daysFromCivil(y, 10, lastSunday(y, 10)) - 1;
  return daysFromCivil(y + 1, 3, lastSunday(y + 1, 3)) - 1;
}

bool eibiRowActive(const EibiRow& r, const std::string& season) {
  int p = r.persistence % 90;  // 90+ = the same codes for utility stations
  bool winter = !season.empty() && season[0] == 'b';
  if (p == 8 || (p == 4 && !winter) || (p == 5 && winter)) return false;
  return parseDaySpec(r.days).kind != DaySpec::Never;
}

// "DDMM" or "DDMM[1121]" -> day and month, false if it isn't a date.
static bool ddmm(const std::string& s, int& d, int& m) {
  if (s.size() < 4) return false;
  for (int i = 0; i < 4; i++)
    if (s[i] < '0' || s[i] > '9') return false;
  if (s.size() > 4 && s[4] != '[') return false;
  d = (s[0] - '0') * 10 + (s[1] - '0');
  m = (s[2] - '0') * 10 + (s[3] - '0');
  return m >= 1 && m <= 12 && d >= 1 && d <= 31;
}

// The occurrence of day/month nearest the middle of the season.
static int32_t nearSeason(int d, int m, int32_t mid, bool endOfFeb) {
  int my, mm, md;
  civilFromDays(mid, my, mm, md);
  int32_t best = NO_DAY;
  for (int y = my - 1; y <= my + 1; y++) {
    int dd = d > daysInMonth(y, m) ? daysInMonth(y, m) : d;
    if (endOfFeb && m == 2 && d == 28) dd = daysInMonth(y, 2);
    int32_t z = daysFromCivil(y, m, dd);
    if (best == NO_DAY || (z > mid ? z - mid : mid - z) < (best > mid ? best - mid : mid - best)) best = z;
  }
  return best;
}

void resolveEibiDates(EibiRow& r, const std::string& season) {
  r.dateFrom = r.dateTo = NO_DAY;
  int32_t first = seasonFirstDay(season), last = seasonLastDay(season);
  if (first == NO_DAY) return;
  int32_t mid = first + (last - first) / 2;
  int fd, fm, td, tm;
  bool hasFrom = ddmm(r.startDate, fd, fm), hasTo = ddmm(r.stopDate, td, tm);
  if (hasTo) r.dateTo = nearSeason(td, tm, mid, true);
  if (hasFrom) {
    // A stop within two days of the season's end (not a month's 31st) means "runs the season out".
    bool endsSeason = hasTo && td != 31 && (r.dateTo > last ? r.dateTo - last : last - r.dateTo) <= 2;
    if (r.persistence % 90 == 6 || (hasTo && !endsSeason)) {
      r.dateFrom = nearSeason(fd, fm, mid, false);
      // A window that wraps New Year (e.g. Nov-Feb) starts the year before it ends.
      if (r.dateTo != NO_DAY && r.dateFrom > r.dateTo) {
        int y, m, d;
        civilFromDays(r.dateFrom, y, m, d);
        r.dateFrom = daysFromCivil(y - 1, m, d > daysInMonth(y - 1, m) ? daysInMonth(y - 1, m) : d);
      }
    }
  }
}

std::string latin1ToUtf8(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (unsigned char ch : s) {
    if (ch < 0x80) {
      o += (char)ch;
    } else {
      o += (char)(0xC0 | (ch >> 6));
      o += (char)(0x80 | (ch & 0x3F));
    }
  }
  return o;
}

void EibiCollector::feed(const std::string& line) {
  EibiRow r;
  if (!parseEibiLine(line, r)) return;
  valid_++;
  if (r.khz < minKhz_ || r.khz > maxKhz_) return;
  if (!eibiRowActive(r, season_)) return;
  resolveEibiDates(r, season_);
  for (size_t k = 0; k < keys_.size(); k++) {
    if (keys_[k].station != r.station) continue;
    if (!keys_[k].lang.empty() && keys_[k].lang != r.lang) continue;
    if (rows_[k].size() >= 64) continue;  // more than any real station airs in a season: a bad file
    bool dup = false;
    for (const auto& e : rows_[k])
      if (e.khz == r.khz && e.startMin == r.startMin && e.endMin == r.endMin && e.days == r.days &&
          e.dateFrom == r.dateFrom && e.dateTo == r.dateTo)
        dup = true;
    if (!dup) rows_[k].push_back(r);
  }
}

std::string formatHHMM(int minutes) {
  char buf[16];
  snprintf(buf, sizeof buf, "%02d:%02d", minutes / 60, minutes % 60);
  return buf;
}

}  // namespace shantyman
