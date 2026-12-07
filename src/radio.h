#pragma once
// Streamed radio (Stage 1): the dial frequency picks a station from the table, and the
// WiiM plays its stream. Stage 2 adds a TunerSource for the Si4732 behind the same calls.
#include <Arduino.h>

#include "bands.h"
#include "station_table.h"

namespace radio {

void begin();
bool loadStations();                     // /stations.json
bool saveStations(const String& json);   // validate + write, then reload
String stationsJson();  // the saved list as it is; "" if it couldn't be read just now
uint32_t revision();                     // bumps on every save (app reloads its copy)

void selectBand(shantyman::Band band);      // switch to AM/SW/FM (also selects the radio source)
void tuneBy(int detents);                // tuning knob
void tuneTo(uint32_t khz);               // app slider
void nextStation(int dir);               // tune knob press / app buttons
void toggleFavorite();                   // band button hold
void removeFavorite(uint32_t khz);       // app: ✕ on a favorite (current band)
void nextFavorite();                     // band button tap while that band is active
void update(uint32_t now);               // settle timer, stream switching, result handling
void playInternet(int idx);              // Internet tab: play that entry (selects the source)
void stepInternet(int dir, bool now);    // next/previous Internet entry (now = skip the settle wait)
void playGenre(const String& tag, const String& label);  // a genre on the Internet source (next = another station)
bool playingGenre();
void resume();                           // replay current station (after power-on / source change)
bool overTheAir();                       // Stage 2: the receiver is playing (not a stream)
void scan(shantyman::Band b);            // Stage 2: look for stations on a band (tuner.h)
String stationNameAt(shantyman::Band b, uint32_t khz);  // the station list's name there, now ("" none)

const shantyman::StationTable& table();
int utcMinute();                         // -1 until NTP has set the clock
int32_t utcDay();                        // UTC days since 1970, shantyman::NO_DAY until NTP

}  // namespace radio
