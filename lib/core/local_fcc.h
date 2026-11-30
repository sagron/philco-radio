#pragma once
// Local AM/FM stations from the FCC's AM Query / FM Query (pipe-delimited text output),
// and which one to play on each frequency.
//
// Two stations can share a frequency (different cities, far enough apart not to interfere).
// For each frequency we rank what's licensed within range of your ZIP code by a rough
// received-signal score, power / distance², so a 50 kW station 40 km away beats a 250 W
// translator 30 km away. The best one plays automatically; the others are kept as
// alternatives the app can offer ("Also on 97.3: …"). A station you add yourself always wins.
#include <stdint.h>

#include <string>
#include <vector>

#include "bands.h"

namespace shantyman {

struct FccRecord {
  Band band = Band::FM;
  uint32_t khz = 0;
  std::string call, service, status, city, state, hours;  // hours: AM Daytime/Nighttime/Unlimited
  std::string name;  // station / programme name, when the list has one (non-US lists)
  std::string rb;    // its stream's Radio Browser id, when the list found one
  std::string types; // "news,talk": what it plays, for the app's filter
  float kw = 0;
  double lat = 0, lon = 0;
  bool hasPos = false;
};

// One line of AM/FM Query pipe output. Field positions are found by content (the frequency
// unit, the N/S…W/E coordinate group, the "kW" power, the status code) rather than fixed
// indexes. Returns false for headers, blank lines and anything that isn't a station.
bool parseFccLine(const std::string& line, FccRecord& out);

// One line of a per-country station list (tools/stations/build.py, outside the US):
//   band|khz|call|name|city|region|lat|lon|kw|hours[|stream[|types]]
// Read as a licensed record so pickLocal ranks it like an FCC one. False for anything malformed
// or off the radio's AM/FM dial.
bool parseListLine(const std::string& line, FccRecord& out);

double distanceKm(double lat1, double lon1, double lat2, double lon2);

struct LocalPick {
  std::string call, name, city, state, service, rb, types;
  float kw = 0;
  float km = 0;
  bool daytimeOnly = false;
};
struct LocalFrequency {
  Band band = Band::FM;
  uint32_t khz = 0;
  std::vector<LocalPick> picks;  // best first, at most 3
};

// Licensed records within maxKm (per band) of lat/lon, grouped by frequency, best first.
// Boosters (FB) and non-licensed records are dropped; one entry per call sign.
std::vector<LocalFrequency> pickLocal(const std::vector<FccRecord>& recs, double lat, double lon, float maxKmFm,
                                      float maxKmAm);

// "WXYZ", "KAB", "WXYZ-FM" -> true (US broadcast call sign); base gets "WXYZ".
bool usCallSign(const std::string& s, std::string* base = nullptr);

// Degrees -> degrees / minutes / seconds (seconds rounded), for the FCC query URL.
void toDms(double deg, int& d, int& m, int& s);

}  // namespace shantyman
