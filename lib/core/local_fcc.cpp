#include "local_fcc.h"
#include "location.h"

#include <ctype.h>
#include <math.h>

#include <cmath>
#include <stdlib.h>

#include <algorithm>
#include <map>

namespace shantyman {

static std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

static bool isNumber(const std::string& s) {
  if (s.empty()) return false;
  char* end;
  strtod(s.c_str(), &end);
  return *end == 0;
}

bool parseFccLine(const std::string& line, FccRecord& out) {
  std::vector<std::string> f;
  size_t start = 0;
  for (;;) {
    size_t bar = line.find('|', start);
    f.push_back(trim(line.substr(start, bar == std::string::npos ? std::string::npos : bar - start)));
    if (bar == std::string::npos) break;
    start = bar + 1;
  }
  if (f.size() < 12) return false;
  FccRecord r;
  // Call sign, then frequency with its unit ("97.3  MHz" / "1010  kHz").
  size_t i = 0;
  while (i < f.size() && f[i].empty()) i++;
  if (i + 2 >= f.size()) return false;
  r.call = f[i];
  if (r.call.size() < 3 || r.call.size() > 12) return false;
  for (char c : r.call)
    if (!isalnum((unsigned char)c) && c != '-') return false;
  const std::string& fq = f[i + 1];
  char* end;
  double v = strtod(fq.c_str(), &end);
  if (end == fq.c_str() || !std::isfinite(v) || v <= 0 || v > 1e6) return false;  // before rounding to a whole kHz
  std::string unit = trim(end);
  if (unit == "MHz") {
    r.band = Band::FM;
    r.khz = (uint32_t)lround(v * 1000);
  } else if (unit == "kHz") {
    r.band = Band::AM;
    r.khz = (uint32_t)lround(v);
  } else {
    return false;
  }
  const BandInfo& bi = bandInfo(r.band);
  if (r.khz < bi.minKhz || r.khz > bi.maxKhz) return false;
  r.service = f[i + 2];
  for (size_t k = i + 3; k < f.size(); k++) {
    const std::string& x = f[k];
    if (r.status.empty() && (x == "LIC" || x == "CP" || x == "APP" || x == "STA" || x == "CP MOD")) {
      r.status = x;
      if (k + 2 < f.size() && f[k + 2].size() == 2 && isupper((unsigned char)f[k + 2][0]) && isupper((unsigned char)f[k + 2][1])) {
        r.city = f[k + 1];
        r.state = f[k + 2];
      }
    } else if (r.hours.empty() && (x == "Daytime" || x == "Nighttime" || x == "Unlimited" || x == "Critical Hours")) {
      r.hours = x;
    } else if (x.size() > 2 && x.compare(x.size() - 2, 2, "kW") == 0) {
      // FM lists horizontal and vertical power ("-" or "0." when one isn't used): keep the larger.
      float kw = (float)atof(x.c_str());
      if (std::isfinite(kw) && kw > r.kw && kw < 1e4f) r.kw = kw;
    } else if (!r.hasPos && (x == "N" || x == "S") && k + 7 < f.size() && (f[k + 4] == "W" || f[k + 4] == "E") &&
               isNumber(f[k + 1]) && isNumber(f[k + 2]) && isNumber(f[k + 3]) && isNumber(f[k + 5]) &&
               isNumber(f[k + 6]) && isNumber(f[k + 7])) {
      double la = atof(f[k + 1].c_str()) + atof(f[k + 2].c_str()) / 60 + atof(f[k + 3].c_str()) / 3600;
      double lo = atof(f[k + 5].c_str()) + atof(f[k + 6].c_str()) / 60 + atof(f[k + 7].c_str()) / 3600;
      r.lat = x == "S" ? -la : la;
      r.lon = f[k + 4] == "W" ? -lo : lo;
      r.hasPos = true;
      k += 7;
    }
  }
  if (!r.hasPos || !validCoords(r.lat, r.lon)) return false;
  out = r;
  return true;
}

double distanceKm(double lat1, double lon1, double lat2, double lon2) {
  const double R = 6371.0, p = M_PI / 180;
  double h = pow(sin((lat2 - lat1) * p / 2), 2) + cos(lat1 * p) * cos(lat2 * p) * pow(sin((lon2 - lon1) * p / 2), 2);
  return 2 * R * asin(sqrt(h));
}

bool parseListLine(const std::string& line, FccRecord& out) {
  std::vector<std::string> f;
  size_t start = 0;
  for (;;) {
    size_t bar = line.find('|', start);
    f.push_back(line.substr(start, bar == std::string::npos ? std::string::npos : bar - start));
    if (bar == std::string::npos || f.size() > 12) break;
    start = bar + 1;
  }
  if (f.size() < 10 || f.size() > 12) return false;
  if (!f.back().empty() && f.back().back() == '\r') f.back().pop_back();
  Band band;
  if (!bandFromName(f[0].c_str(), band) || band == Band::SW) return false;
  char* end = nullptr;
  unsigned long khz = strtoul(f[1].c_str(), &end, 10);
  if (end == f[1].c_str() || *end) return false;
  const BandInfo& bi = bandInfo(band);
  if (khz < bi.minKhz || khz > bi.maxKhz) return false;  // off this dial (e.g. Japan's 76–90 MHz)
  double la = strtod(f[6].c_str(), &end);
  if (end == f[6].c_str()) return false;
  double lo = strtod(f[7].c_str(), &end);
  if (end == f[7].c_str()) return false;
  if (!validCoords(la, lo)) return false;  // also refuses NaN, which slips past < and >
  if (f[2].empty() && f[3].empty()) return false;
  out = FccRecord();
  out.band = band;
  out.khz = (uint32_t)khz;
  out.call = f[2].empty() ? f[3] : f[2];
  out.name = f[3];
  out.city = f[4];
  out.state = f[5];
  out.lat = la;
  out.lon = lo;
  out.hasPos = true;
  out.kw = (float)strtod(f[8].c_str(), nullptr);
  if (!std::isfinite(out.kw) || out.kw < 0 || out.kw > 1e4f) out.kw = 0;
  out.status = "LIC";
  out.service = band == Band::FM ? "FM" : "AM";
  out.hours = f[9] == "Daytime" ? "Daytime" : "Unlimited";
  if (f.size() == 12) {  // types: lower-case words and commas only
    bool ok = f[11].size() <= 64;
    for (char c : f[11]) ok = ok && ((c >= 'a' && c <= 'z') || c == ',');
    if (ok) out.types = f[11];
  }
  if (f.size() >= 11) {  // a Radio Browser id: 36 hex digits and dashes, nothing else
    bool ok = f[10].size() == 36;
    for (char c : f[10]) ok = ok && (isxdigit((unsigned char)c) || c == '-');
    if (ok) out.rb = f[10];
  }
  return true;
}

static float score(const LocalPick& p) {
  float km = std::max(p.km, 1.0f);
  float kw = p.kw > 0 ? p.kw : 0.1f;  // power missing: treat as a small station
  return kw / (km * km);
}

std::vector<LocalFrequency> pickLocal(const std::vector<FccRecord>& recs, double lat, double lon, float maxKmFm,
                                      float maxKmAm) {
  // One entry per call sign and frequency. AM stations have separate day, night and
  // critical-hours records: rank by the strongest (daytime) power, and note whether the
  // station is licensed to stay on at night at all.
  std::map<std::string, LocalPick> byCall;
  std::map<std::string, std::pair<Band, uint32_t>> freqOf;
  std::map<std::string, bool> hasNight;
  for (const auto& r : recs) {
    // Licensed stations only; skip boosters (FB), backup transmitters (FS) and allotments (FA).
    if (r.status != "LIC" || r.service == "FB" || r.service == "FS" || r.service == "FA") continue;
    float km = (float)distanceKm(lat, lon, r.lat, r.lon);
    if (km > (r.band == Band::FM ? maxKmFm : maxKmAm)) continue;
    std::string key = r.call + "@" + std::to_string(r.khz);
    bool night = r.band == Band::FM || r.hours == "Nighttime" || r.hours == "Unlimited";
    if (night) hasNight[key] = true;
    auto it = byCall.find(key);
    if (it != byCall.end() && r.kw <= it->second.kw) continue;
    LocalPick p;
    p.call = r.call;
    p.name = r.name;
    p.rb = r.rb;
    p.types = r.types;
    p.city = r.city;
    p.state = r.state;
    p.service = r.service;
    p.kw = r.kw;
    p.km = km;
    byCall[key] = p;
    freqOf[key] = {r.band, r.khz};
  }
  std::map<std::pair<int, uint32_t>, LocalFrequency> groups;
  for (auto& kv : byCall) {
    auto bf = freqOf[kv.first];
    kv.second.daytimeOnly = bf.first == Band::AM && !hasNight[kv.first];
    auto& g = groups[{(int)bf.first, bf.second}];
    g.band = bf.first;
    g.khz = bf.second;
    g.picks.push_back(kv.second);
  }
  std::vector<LocalFrequency> out;
  for (auto& kv : groups) {
    auto& p = kv.second.picks;
    std::sort(p.begin(), p.end(), [](const LocalPick& a, const LocalPick& b) {
      if (a.daytimeOnly != b.daytimeOnly) return !a.daytimeOnly;  // full-time stations first
      if (a.rb.empty() != b.rb.empty()) return !a.rb.empty();      // then ones with a known stream
      return score(a) > score(b);
    });
    if (p.size() > 3) p.resize(3);
    out.push_back(kv.second);
  }
  return out;
}

bool usCallSign(const std::string& s, std::string* base) {
  size_t dash = s.find('-');
  std::string b = s.substr(0, dash);
  if (b.size() < 3 || b.size() > 4 || (b[0] != 'K' && b[0] != 'W')) return false;
  for (char c : b)
    if (c < 'A' || c > 'Z') return false;
  if (dash != std::string::npos) {
    std::string suf = s.substr(dash + 1);
    if (suf != "FM" && suf != "AM" && suf != "LP" && suf != "HD" && suf != "LD") return false;
  }
  if (base) *base = b;
  return true;
}

void toDms(double deg, int& d, int& m, int& s) {
  deg = fabs(deg);
  long total = lround(deg * 3600);
  d = (int)(total / 3600);
  m = (int)(total / 60 % 60);
  s = (int)(total % 60);
}

}  // namespace shantyman
