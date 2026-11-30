#pragma once
// Dates for broadcast schedules: civil (UTC) day numbers, the tabular Islamic calendar
// (for EiBi's Ramadan and Haj specials) and EiBi's days-of-operation field.
// Pure C++, unit-tested on a PC.
#include <stdint.h>

#include <string>

namespace shantyman {

constexpr int32_t NO_DAY = INT32_MIN;  // "date unknown"

// Days since 1970-01-01 (UTC) <-> year/month/day. Proleptic Gregorian.
int32_t daysFromCivil(int y, int m, int d);
void civilFromDays(int32_t z, int& y, int& m, int& d);
inline int weekdayOf(int32_t z) { return (int)((z % 7 + 11) % 7); }  // 0 = Sunday
bool isLeap(int y);
int daysInMonth(int y, int m);

// "2026-11-01" -> day number, NO_DAY if malformed. And back.
int32_t parseIsoDate(const std::string& s);
std::string formatIsoDate(int32_t z);

// Tabular (arithmetical) Islamic calendar. It can differ from the moon-sighting dates a
// country announces by a day or two.
void islamicFromDays(int32_t z, int& y, int& m, int& d);

// EiBi's days field (also what users type in the app):
//   ""            every day
//   Mo-Fr Sa,Su SaSu We-Mo Tu,Th   weekdays (ranges may wrap the weekend)
//   1245  67  7  1-5               weekdays by number, 1 = Monday .. 7 = Sunday
//   1.Sa  3.Mo                     n-th weekday of the month
//   Last7  LastSa                  last weekday of the month (7 = Sunday)
//   15Sep                          one date
//   Ram  Haj                       Ramadan / the Hajj days (8-13 Dhu al-Hijjah)
//   alt harm imod spur RSHD        not a regular broadcast: never on air
//   irr test (anything else)       irregular: counted as on air (the schedule can't say)
struct DaySpec {
  enum Kind : uint8_t { Daily, Weekdays, Nth, Last, Date, Ramadan, Hajj, Irregular, Never };
  Kind kind = Daily;
  uint8_t mask = 0x7F;  // Weekdays: bit per weekday, bit 0 = Sunday
  uint8_t n = 0;        // Nth: 1..5
  uint8_t wday = 0;     // Nth/Last: 0 = Sunday
  uint8_t month = 0, day = 0;  // Date
  bool matches(int32_t z) const;  // on the UTC day z?
};
DaySpec parseDaySpec(const std::string& s);

}  // namespace shantyman
