#pragma once
// Station-data map tiles (tools/stations/build.py write_tiles): the world in 2° × 2° tiles named
// by their south-west corner ("34_-88"), indexed per 10° block ("30_-90"). A radio downloads only
// the tiles that reach within its range.
#include <string>
#include <vector>

namespace shantyman {

constexpr int TILE_DEG = 2;
constexpr int TILE_BLOCK_DEG = 10;

struct TileRef {
  int lat = 0, lon = 0;  // south-west corner, degrees
};

// Tiles any part of which may lie within km of lat/lon (a little generous at the edges).
std::vector<TileRef> tilesAround(double lat, double lon, double km);
std::string tileKey(const TileRef& t);   // "34_-88"
std::string blockKey(const TileRef& t);  // the 10° block it's indexed in: "30_-90"

// The local-stations range setting, kept to what makes sense (30–300 km; 0 or junk → 120).
int clampRangeKm(int km);

}  // namespace shantyman
