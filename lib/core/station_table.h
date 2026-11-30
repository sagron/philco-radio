#pragma once
// Station table: maps dial frequencies to internet streams.
// Pure C++ (no Arduino), so it can be unit-tested on a PC.
#include <stdint.h>
#include <string>
#include <vector>

#include "bands.h"
#include "calendar.h"

namespace shantyman {

// UTC time window in minutes since midnight. Wraps past midnight when end < start.
// days and dates apply to the UTC day the slot *starts* on, as in EiBi: a "Sa 2300-0100"
// slot is still on air at 00:30 UTC Sunday, but not at 00:30 Saturday.
struct TimeWindow {
  TimeWindow() = default;
  TimeWindow(uint16_t start, uint16_t end, DaySpec d = DaySpec()) : startMin(start), endMin(end), days(d) {}
  uint16_t startMin = 0;
  uint16_t endMin = 0;
  DaySpec days;                // every day by default
  int32_t dateFrom = NO_DAY;   // first and last UTC day it runs (inclusive), NO_DAY = open
  int32_t dateTo = NO_DAY;
  // utcDay: days since 1970-01-01 (UTC), NO_DAY = unknown (days and dates ignored)
  bool contains(int utcMinute, int32_t utcDay = NO_DAY) const;
};

struct Station {
  Band band = Band::FM;
  uint32_t khz = 0;
  std::string name;
  std::string rbUuid;   // Radio Browser station UUID (preferred)
  std::string rbName;   // or: Radio Browser name search, top result by popularity
  std::string url;      // fixed stream URL (fallback)
  uint8_t preset = 0;   // WiiM preset number 1..n for app-only stations (0 = none)
  std::vector<TimeWindow> windows;  // empty = always on air (normal for AM/FM)

  bool onAirAt(int utcMinute, int32_t utcDay = NO_DAY) const;
};

// Parse "HH:MM" -> minutes since midnight. Returns -1 on bad input.
int parseHHMM(const std::string& s);

class StationTable {
 public:
  std::vector<Station> stations;
  std::vector<Station> internet;  // Internet tab: streams and WiiM presets with no dial spot

  // Nearest station on `band` within the band's snap distance of `khz` that is on air
  // at `utcMinute` (pass -1 if the time is unknown: windows are then ignored).
  const Station* find(Band band, uint32_t khz, int utcMinute, int32_t utcDay = NO_DAY) const;

  // Next on-air station above (dir=+1) or below (dir=-1) `khz`, wrapping around the band.
  const Station* next(Band band, uint32_t khz, int utcMinute, int dir, int32_t utcDay = NO_DAY) const;

  size_t countOnBand(Band band) const;
};

}  // namespace shantyman
