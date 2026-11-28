#pragma once
// Local stations for any AM/FM frequency you tune to, from your ZIP code.
//
// The ZIP code (set in the app) is turned into coordinates, then the FCC's AM and FM
// databases are asked for every licensed station within range. For each frequency the
// strongest-looking station plays (power / distance², full-time AM before daytime-only);
// the others are kept as alternatives the app offers. A station in your own list on that
// frequency always takes priority. Refreshed monthly while the radio is off, and whenever the
// ZIP code changes. Saved in /local.json.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "station_table.h"

namespace local {

void begin();
void loop(uint32_t now);
void setZip(const String& zip);      // new ZIP: refresh now
void updateNow();
void setAuto(bool on);               // off: tuning only finds stations in your own list
bool enabled();

const philco::StationTable& table(); // top pick per frequency (band, khz, name, rbName = call)
uint32_t revision();                 // bumps when the list changes (the app re-fetches)
String json();                       // /api/local
void addStatus(JsonObject o);

}  // namespace local
