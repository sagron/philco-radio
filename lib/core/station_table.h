#pragma once
// Station table: maps dial frequencies to internet streams.
// Pure C++ (no Arduino), so it can be unit-tested on a PC.
#include <stdint.h>
#include <string>
#include <vector>

#include "bands.h"

namespace philco {

constexpr uint8_t ALL_DAYS = 0x7F;

// UTC time window in minutes since midnight. Wraps past midnight when end < start.
// days: bit per UTC weekday the window *starts* on (bit 0 = Sunday .. bit 6 = Saturday), as in
// EiBi: a "Sa 2300-0100" slot is still on air at 00:30 UTC Sunday, but not at 00:30 Saturday.
struct TimeWindow {
  uint16_t startMin = 0;
  uint16_t endMin = 0;
  uint8_t days = ALL_DAYS;
  // utcWday: 0 = Sunday, -1 = unknown (days ignored)
  bool contains(int utcMinute, int utcWday = -1) const;
};

// Parse a days field: "" (daily), "Mo-Fr", "Sa,Su", "Fr-Mo" (wraps), "Tu/Th", or EiBi digits
// "1245" / "1-5" (1 = Monday, 7 = Sunday). Unrecognised text ("irr", "alt", "Ram") -> all days,
// so a broadcaster is never hidden by a note we can't interpret.
uint8_t parseDays(const std::string& s);
// Canonical form for stations.json: "" for every day, else e.g. "Mo-Fr", "Sa,Su", "Mo,We-Fr".
std::string formatDays(uint8_t mask);

struct Station {
  Band band = Band::FM;
  uint32_t khz = 0;
  std::string name;
  std::string rbUuid;   // Radio Browser station UUID (preferred)
  std::string rbName;   // or: Radio Browser name search, top result by popularity
  std::string url;      // fixed stream URL (fallback)
  uint8_t preset = 0;   // WiiM preset number 1..n for app-only stations (0 = none)
  std::vector<TimeWindow> windows;  // empty = always on air (normal for AM/FM)

  bool onAirAt(int utcMinute, int utcWday = -1) const;
};

// Parse "HH:MM" -> minutes since midnight. Returns -1 on bad input.
int parseHHMM(const std::string& s);

class StationTable {
 public:
  std::vector<Station> stations;

  // Nearest station on `band` within the band's snap distance of `khz` that is on air
  // at `utcMinute` (pass -1 if the time is unknown: windows are then ignored).
  const Station* find(Band band, uint32_t khz, int utcMinute, int utcWday = -1) const;

  // Next on-air station above (dir=+1) or below (dir=-1) `khz`, wrapping around the band.
  const Station* next(Band band, uint32_t khz, int utcMinute, int dir, int utcWday = -1) const;

  size_t countOnBand(Band band) const;
};

}  // namespace philco
