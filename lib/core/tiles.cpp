#include "tiles.h"

#include <math.h>

namespace shantyman {

static int floorTo(double v, int step) { return (int)floor(v / step) * step; }

std::vector<TileRef> tilesAround(double lat, double lon, double km) {
  std::vector<TileRef> out;
  if (km < 0) km = 0;
  double dLat = km / 111.0;
  double latMax = fmin(89.9, lat + dLat), latMin = fmax(-89.9, lat - dLat);
  // Longitude degrees shrink toward the poles: use the widest (the latitude nearest the pole).
  double worst = cos(fmax(fabs(latMin), fabs(latMax)) * M_PI / 180);
  double dLon = worst > 0.01 ? km / (111.0 * worst) : 360;
  if (dLon >= 180) dLon = 180;
  double lonMin = lon - dLon, lonMax = lon + dLon;
  for (int la = floorTo(latMin, TILE_DEG); la <= floorTo(latMax, TILE_DEG); la += TILE_DEG) {
    for (int lo = floorTo(lonMin, TILE_DEG); lo <= floorTo(lonMax, TILE_DEG); lo += TILE_DEG) {
      int w = ((lo + 180) % 360 + 360) % 360 - 180;  // across the date line
      bool dup = false;
      for (const auto& t : out) dup = dup || (t.lat == la && t.lon == w);
      if (!dup) out.push_back({la, w});
    }
  }
  return out;
}

int clampRangeKm(int km) {
  if (km <= 0) return 120;
  return km < 30 ? 30 : km > 300 ? 300 : km;
}

std::string tileKey(const TileRef& t) { return std::to_string(t.lat) + "_" + std::to_string(t.lon); }

std::string blockKey(const TileRef& t) {
  return std::to_string(floorTo(t.lat, TILE_BLOCK_DEG)) + "_" + std::to_string(floorTo(t.lon, TILE_BLOCK_DEG));
}

}  // namespace shantyman
