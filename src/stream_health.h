#pragma once
// Which stream works for each station.
//  - When a station plays, the stream that worked is remembered and tried first next time
//    (so a fallback found once sticks), and a station whose streams all fail is flagged.
//  - Once a week, while the radio is off, every station's stream is checked in the
//    background, so dead ones show up in the app before you tune to silence.
// Stations are identified by key(): Radio Browser UUID, "name:<search>", or pinned URL.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "station_table.h"

namespace streams {

enum Health : uint8_t { Unknown = 0, Ok = 1, Bad = 2 };

std::string key(const shantyman::Station& s);  // "" for WiiM presets (not checked)

void begin();
void loop(uint32_t now);
constexpr int INTERNET = 3;       // checkNow(): the Internet tab's stations
constexpr int LOCAL = 4;          // checkNow(): the local stations found for the current place
void checkNow(int band = -1);    // one band (shantyman::Band), INTERNET, or -1 for every station
void setAuto(bool on);

String lastGood(const std::string& key);
void markResult(const std::string& key, bool ok, const String& url);

String json();                    // /api/health: {"<key>": {"s":1,"t":epoch,"url":"..."}}
uint32_t revision();              // bumps when results change (the app re-fetches)
void addStatus(JsonObject o);     // auto, running (and which band), checked, bad count

}  // namespace streams
