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
// The content location: a place picked on any screen (guests too) whose stations are offered
// instead of the radio's own location's. Searches are cached per place, so switching is instant.
bool setHere(double lat, double lon, const String& label, const String& countryCode);
void clearHere();                    // back to the radio's own location
void setRange(int km);               // how far out to look (FM; AM a quarter more), 30–300 km
int range();
bool prefetch(double lat, double lon, const String& label, const String& countryCode);  // a favourite, ahead of time
bool systemLocation(double& lat, double& lon, String& label, String& cc);   // the admin's setting
bool contentLocation(double& lat, double& lon, String& label, String& cc);  // what stations follow
void addPlace(JsonObject o);         // state: {picked, lat, lon, label, cc, sys, sysCc}
void fromJson(JsonObjectConst o);    // a backup file from before format 2: {mode, source, zip | lat, lon}
void updateNow();
void setAuto(bool on);               // off: tuning only finds stations in your own list
bool enabled();

const shantyman::StationTable& table(); // top pick per frequency (band, khz, name, rbName = call)
uint32_t revision();                 // bumps when the list changes (the app re-fetches)
String json();                       // /api/local; "" if it couldn't be read just now
void addStatus(JsonObject o);

}  // namespace local
