#pragma once
// Local stations for any AM/FM frequency you tune to, from where the radio is.
//
// The location is estimated from the internet connection unless it's fixed in the app (a ZIP
// code, coordinates, or the phone's location). Its coordinates go to the FCC's AM and FM
// databases are asked for every licensed station within range. For each frequency the
// strongest-looking station plays (power / distance², full-time AM before daytime-only);
// the others are kept as alternatives the app offers. A station in your own list on that
// frequency always takes priority. Refreshed monthly while the radio is off, and whenever the
// location changes. Saved in /local.json.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "station_table.h"

namespace local {

void begin();
void loop(uint32_t now);
// Location (src/local_stations.cpp): automatic from the internet connection (the default),
// or fixed. setZip("") goes back to automatic.
void setZip(const String& zip);      // fixed: a ZIP code; refresh now
bool setCoords(double lat, double lon, const char* from);  // fixed: from "phone" or typed "coords"
void setAutoLocation();              // automatic: estimate from the internet connection, re-check weekly
void toJson(JsonObject o);           // for backups: {mode, source, zip | lat, lon}
void fromJson(JsonObjectConst o);
void updateNow();
void setAuto(bool on);               // off: tuning only finds stations in your own list
bool enabled();

const philco::StationTable& table(); // top pick per frequency (band, khz, name, rbName = call)
uint32_t revision();                 // bumps when the list changes (the app re-fetches)
String json();                       // /api/local
void addStatus(JsonObject o);

}  // namespace local
