#pragma once
// EiBi shortwave schedule helpers (http://www.eibispace.de/). Pure C++, unit-tested on a PC.
//
// CSV columns (semicolon separated, Latin-1):
//   kHz;Time(UTC);Days;ITU;Station;Lng;Target;Remarks;P;Start;Stop
// Seasons: "A" runs from the last Sunday of March, "B" from the last Sunday of October.
// Files are named for the year the season starts: sked-a26.csv, sked-b26.csv (Oct 2026 - Mar 2027).
#include <stdint.h>

#include <string>
#include <vector>

namespace philco {

struct EibiRow {
  uint32_t khz = 0;
  uint16_t startMin = 0;  // minutes since 00:00 UTC
  uint16_t endMin = 0;    // 1440 for "2400"
  std::string days, station, lang, target;
};

// Day of week, 0 = Sunday.
int dayOfWeek(int y, int m, int d);
// Day of month of the last Sunday in month m.
int lastSunday(int y, int m);
// Season code for a UTC date, e.g. "b26".
std::string eibiSeason(int y, int m, int d);
// "sked-b26.csv"
inline std::string eibiFileName(const std::string& season) { return "sked-" + season + ".csv"; }

// Parse one CSV line. Returns false for the header, comments and malformed lines.
// The file is Latin-1; station and target come back as UTF-8 (to match stations.json).
bool parseEibiLine(const std::string& line, EibiRow& out);

std::string latin1ToUtf8(const std::string& s);

// A broadcaster the user picked in the importer. lang "" = any language.
struct EibiKey {
  std::string station, lang;
};

// Feed the season file line by line; collects the current slots of each key inside the
// dial's shortwave range, without duplicates.
class EibiCollector {
 public:
  EibiCollector(std::vector<EibiKey> keys, uint32_t minKhz, uint32_t maxKhz)
      : keys_(std::move(keys)), rows_(keys_.size()), minKhz_(minKhz), maxKhz_(maxKhz) {}
  void feed(const std::string& line);
  const std::vector<EibiKey>& keys() const { return keys_; }
  const std::vector<EibiRow>& rows(size_t key) const { return rows_[key]; }
  size_t validLines() const { return valid_; }

 private:
  std::vector<EibiKey> keys_;
  std::vector<std::vector<EibiRow>> rows_;
  uint32_t minKhz_, maxKhz_;
  size_t valid_ = 0;
};

// "HH:MM" for minutes since midnight (1440 -> "24:00").
std::string formatHHMM(int minutes);

}  // namespace philco
