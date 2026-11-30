#pragma once
// EiBi shortwave schedule helpers (http://www.eibispace.de/). Pure C++, unit-tested on a PC.
//
// CSV columns (semicolon separated, Latin-1):
//   kHz;Time(UTC);Days;ITU;Station;Lng;Target;Remarks;P;Start;Stop
// Seasons: "A" runs from the last Sunday of March, "B" from the last Sunday of October.
// Files are named for the year the season starts: sked-a26.csv, sked-b26.csv (Oct 2026 - Mar 2027).
#include <stdint.h>

#include "calendar.h"

#include <string>
#include <vector>

namespace shantyman {

struct EibiRow {
  uint32_t khz = 0;
  uint16_t startMin = 0;  // minutes since 00:00 UTC
  uint16_t endMin = 0;    // 1440 for "2400"
  std::string days, station, lang, target;
  int persistence = 0;               // column P (blank = 0)
  std::string startDate, stopDate;   // columns Start/Stop: "DDMM", maybe "DDMM[note]"
  int32_t dateFrom = NO_DAY, dateTo = NO_DAY;  // filled by resolveEibiDates
};

// Day of week, 0 = Sunday.
int dayOfWeek(int y, int m, int d);
// Day of month of the last Sunday in month m.
int lastSunday(int y, int m);
// Season code for a UTC date, e.g. "b26".
std::string eibiSeason(int y, int m, int d);
// "sked-b26.csv"
inline std::string eibiFileName(const std::string& season) { return "sked-" + season + ".csv"; }

// First and last UTC day of a season ("b26": 2026-10-25 .. 2027-03-27).
int32_t seasonFirstDay(const std::string& season);
int32_t seasonLastDay(const std::string& season);

// Whether a row is a real broadcast in this season: drops persistence 8 (inactive),
// 4 (winter only) in an A season, 5 (summer only) in a B season, and days codes that
// aren't broadcasts (alt, harm, imod, spur...).
bool eibiRowActive(const EibiRow& r, const std::string& season);

// Turn the yearless Start/Stop columns into real dates within the season:
//  - a stop date ends the entry (a lasting entry, or one half of a window);
//  - a start date counts when there is also a stop date (a window such as Nov-Feb), or
//    when P is 6 ("between the dates given"); a start date beside a stop date on the
//    season's last day only says when the entry began, so it's ignored;
//  - "2802" as a stop date also covers 29 February in a leap year.
void resolveEibiDates(EibiRow& r, const std::string& season);

// Parse one CSV line. Returns false for the header, comments and malformed lines.
// The file is Latin-1; station and target come back as UTF-8 (to match stations.json).
bool parseEibiLine(const std::string& line, EibiRow& out);

std::string latin1ToUtf8(const std::string& s);

// A broadcaster the user picked in the importer. lang "" = any language.
struct EibiKey {
  std::string station, lang;
};

// Feed the season file line by line; collects each key's active slots inside the dial's
// shortwave range (dates resolved), without duplicates.
class EibiCollector {
 public:
  EibiCollector(std::vector<EibiKey> keys, uint32_t minKhz, uint32_t maxKhz, std::string season)
      : keys_(std::move(keys)), rows_(keys_.size()), minKhz_(minKhz), maxKhz_(maxKhz), season_(std::move(season)) {}
  void feed(const std::string& line);
  const std::vector<EibiKey>& keys() const { return keys_; }
  const std::vector<EibiRow>& rows(size_t key) const { return rows_[key]; }
  size_t validLines() const { return valid_; }

 private:
  std::vector<EibiKey> keys_;
  std::vector<std::vector<EibiRow>> rows_;
  uint32_t minKhz_, maxKhz_;
  std::string season_;
  size_t valid_ = 0;
};

// "HH:MM" for minutes since midnight (1440 -> "24:00").
std::string formatHHMM(int minutes);

}  // namespace shantyman
