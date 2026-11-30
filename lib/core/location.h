#pragma once
// Where the radio is, for finding local stations: estimated from the internet connection
// (automatic), or fixed — a ZIP code, coordinates typed in, or the phone's location.
#include <string>

namespace shantyman {

// Latitude -90..90 and longitude -180..180, and not the 0,0 "unknown" point.
bool validCoords(double lat, double lon);

// "41.8781, -87.6298", "41.8781 -87.6298" or "41.8781,-87.6298" -> lat, lon (false if not two
// valid numbers).
bool parseCoords(const std::string& s, double& lat, double& lon);

// Automatic mode: a new estimate replaces the current location only if it's more than
// moveKm away (or there's no current location), so a wobbly internet estimate doesn't keep
// redoing the station search.
bool locationMoved(double lat, double lon, double newLat, double newLon, double moveKm = 30);

// "41.88, -87.63": a place label for coordinates with no name.
std::string coordsLabel(double lat, double lon);

}  // namespace shantyman
