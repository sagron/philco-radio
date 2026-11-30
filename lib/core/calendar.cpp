#include "calendar.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace shantyman {

// Howard Hinnant's algorithms (public domain).
int32_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int32_t)doe - 719468;
}

void civilFromDays(int32_t z, int& y, int& m, int& d) {
  z += 719468;
  const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y = (int)yoe + era * 400 + (m <= 2);
}

bool isLeap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int daysInMonth(int y, int m) {
  static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m == 2 && isLeap(y) ? 29 : dm[m - 1];
}

int32_t parseIsoDate(const std::string& s) {
  int y, m, d;
  char tail;
  if (s.size() != 10 || sscanf(s.c_str(), "%4d-%2d-%2d%c", &y, &m, &d, &tail) != 3) return NO_DAY;
  if (m < 1 || m > 12 || d < 1 || d > daysInMonth(y, m)) return NO_DAY;
  return daysFromCivil(y, m, d);
}

std::string formatIsoDate(int32_t z) {
  int y, m, d;
  civilFromDays(z, y, m, d);
  char buf[16];
  snprintf(buf, sizeof buf, "%04d-%02d-%02d", y, m, d);
  return buf;
}

// Tabular Islamic calendar, civil (Friday) epoch: 1 Muharram 1 AH = Julian day 1948440.
static constexpr long ISLAMIC_EPOCH_JD = 1948440;
static constexpr long UNIX_EPOCH_JD = 2440588;

static long islamicToJd(int y, int m, int d) {
  return d + (59L * (m - 1) + 1) / 2  // ceil(29.5 * (m - 1))
         + (y - 1) * 354L + (3 + 11L * y) / 30 + ISLAMIC_EPOCH_JD - 1;
}

void islamicFromDays(int32_t z, int& y, int& m, int& d) {
  long jd = z + UNIX_EPOCH_JD;
  y = (int)((30 * (jd - ISLAMIC_EPOCH_JD) + 10646) / 10631);
  long first = islamicToJd(y, 1, 1);
  // month = ceil((jd - (29 + first)) / 29.5) + 1, in integers
  long num = 2 * (jd - 29 - first);
  long mm = (num > 0 ? (num + 58) / 59 : -((-num) / 59)) + 1;
  m = (int)(mm < 1 ? 1 : mm > 12 ? 12 : mm);
  d = (int)(jd - islamicToJd(y, m, 1) + 1);
}

// ---- days field

static const char* const WD[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
static const char* const WD_FULL[7] = {"sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"};
static const char* const MONTHS[12] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};

static std::string lower(const std::string& s) {
  std::string o;
  for (char c : s) o += (char)tolower((unsigned char)c);
  return o;
}

// "Mo", "mon", "Monday", "1" (=Monday) .. "7" (=Sunday) -> 0..6 (0 = Sunday), else -1.
static int dayToken(const std::string& t) {
  if (t.size() == 1 && t[0] >= '1' && t[0] <= '7') return (t[0] - '0') % 7;
  if (t.size() < 2) return -1;
  std::string l = lower(t);
  for (int d = 0; d < 7; d++)
    if (l.size() <= strlen(WD_FULL[d]) && strncmp(WD_FULL[d], l.c_str(), l.size()) == 0) return d;
  return -1;
}

// Weekday list: parts separated by ',' or '/', each a single day, a range ("We-Mo") or
// run-together two-letter days ("SaSu", "MoWeFr"). Returns 0 if it isn't one.
static uint8_t weekdayMask(const std::string& s) {
  uint8_t mask = 0;
  size_t i = 0;
  while (i <= s.size()) {
    size_t j = s.find_first_of(",/", i);
    if (j == std::string::npos) j = s.size();
    std::string part = s.substr(i, j - i);
    i = j + 1;
    if (part.empty()) continue;
    size_t dash = part.find('-');
    if (dash != std::string::npos) {
      int a = dayToken(part.substr(0, dash)), b = dayToken(part.substr(dash + 1));
      if (a < 0 || b < 0) return 0;
      for (int d = a;; d = (d + 1) % 7) {
        mask |= 1 << d;
        if (d == b) break;
      }
      continue;
    }
    int d = dayToken(part);
    if (d >= 0) {
      mask |= 1 << d;
      continue;
    }
    if (part.size() % 2) return 0;  // "SaSu"
    for (size_t k = 0; k < part.size(); k += 2) {
      int e = -1;
      for (int w = 0; w < 7; w++)
        if (toupper((unsigned char)part[k]) == WD[w][0] && tolower((unsigned char)part[k + 1]) == WD[w][1]) e = w;
      if (e < 0) return 0;
      mask |= 1 << e;
    }
  }
  return mask;
}

DaySpec parseDaySpec(const std::string& in) {
  DaySpec r;
  std::string s;
  for (char c : in)
    if (!isspace((unsigned char)c)) s += c;
  if (s.empty()) return r;
  std::string l = lower(s);

  if (l.compare(0, 3, "alt") == 0 || l == "harm" || l == "imod" || l == "spur" || l == "rshd") {
    r.kind = DaySpec::Never;
    return r;
  }
  if (l == "ram") {
    r.kind = DaySpec::Ramadan;
    return r;
  }
  if (l == "haj") {
    r.kind = DaySpec::Hajj;
    return r;
  }
  // Digit run "1245" (a single digit falls through to the weekday list)
  bool digits = s.size() > 1;
  for (char c : s) digits &= c >= '1' && c <= '7';
  if (digits) {
    r.kind = DaySpec::Weekdays;
    r.mask = 0;
    for (char c : s) r.mask |= 1 << ((c - '0') % 7);
    return r;
  }
  // "1.Sa"
  if (s.size() >= 4 && s[0] >= '1' && s[0] <= '5' && s[1] == '.') {
    int d = dayToken(s.substr(2));
    if (d >= 0) {
      r.kind = DaySpec::Nth;
      r.n = (uint8_t)(s[0] - '0');
      r.wday = (uint8_t)d;
      return r;
    }
  }
  // "Last7", "LastSa"
  if (l.compare(0, 4, "last") == 0 && s.size() > 4) {
    int d = dayToken(s.substr(4));
    if (d >= 0) {
      r.kind = DaySpec::Last;
      r.wday = (uint8_t)d;
      return r;
    }
  }
  // "15Sep"
  {
    size_t k = 0;
    while (k < s.size() && isdigit((unsigned char)s[k])) k++;
    if (k >= 1 && k <= 2 && s.size() == k + 3) {
      std::string mon = lower(s.substr(k));
      for (int m = 0; m < 12; m++)
        if (mon == MONTHS[m]) {
          int day = atoi(s.substr(0, k).c_str());
          if (day >= 1 && day <= 31) {
            r.kind = DaySpec::Date;
            r.month = (uint8_t)(m + 1);
            r.day = (uint8_t)day;
            return r;
          }
        }
    }
  }
  uint8_t mask = weekdayMask(s);
  if (mask) {
    r.kind = mask == 0x7F ? DaySpec::Daily : DaySpec::Weekdays;
    r.mask = mask;
    return r;
  }
  r.kind = DaySpec::Irregular;
  return r;
}

bool DaySpec::matches(int32_t z) const {
  int y, m, d, wd = weekdayOf(z);
  switch (kind) {
    case Daily:
    case Irregular:
      return true;
    case Never:
      return false;
    case Weekdays:
      return mask >> wd & 1;
    case Nth:
      civilFromDays(z, y, m, d);
      return wd == wday && (d - 1) / 7 + 1 == n;
    case Last:
      civilFromDays(z, y, m, d);
      return wd == wday && d + 7 > daysInMonth(y, m);
    case Date:
      civilFromDays(z, y, m, d);
      return m == month && d == day;
    case Ramadan:
      islamicFromDays(z, y, m, d);
      return m == 9;
    case Hajj:
      islamicFromDays(z, y, m, d);
      return m == 12 && d >= 8 && d <= 13;
  }
  return true;
}

}  // namespace shantyman
