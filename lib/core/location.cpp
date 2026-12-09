#include "location.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "local_fcc.h"

namespace shantyman {

bool validCoords(double lat, double lon) {
  if (!std::isfinite(lat) || !std::isfinite(lon)) return false;
  if (lat < -90 || lat > 90 || lon < -180 || lon > 180) return false;
  return !(std::fabs(lat) < 1e-6 && std::fabs(lon) < 1e-6);
}

bool parseCoords(const std::string& s, double& lat, double& lon) {
  const char* p = s.c_str();
  char* end = nullptr;
  double a = std::strtod(p, &end);
  if (end == p) return false;
  p = end;
  while (*p == ' ' || *p == ',' || *p == '\t') p++;
  double b = std::strtod(p, &end);
  if (end == p) return false;
  for (p = end; *p; p++)
    if (*p != ' ' && *p != '\t') return false;
  if (!validCoords(a, b)) return false;
  lat = a;
  lon = b;
  return true;
}

bool locationMoved(double lat, double lon, double newLat, double newLon, double moveKm) {
  if (!validCoords(newLat, newLon)) return false;
  if (!validCoords(lat, lon)) return true;
  return distanceKm(lat, lon, newLat, newLon) > moveKm;
}

std::string coordsLabel(double lat, double lon) {
  char b[40];
  std::snprintf(b, sizeof b, "%.2f, %.2f", lat, lon);
  return b;
}

}  // namespace shantyman
