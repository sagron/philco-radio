#pragma once
// Keeps imported shortwave stations in step with the EiBi schedule (eibispace.de).
//
// Once a day, while the radio is switched off, the current season's CSV is fetched (only if
// it changed since the last check) and every broadcaster picked in the app's importer gets
// its current frequencies and times. Name and stream stay as the user set them. A
// broadcaster missing from the new file keeps its old slots and is marked "stale".
#include <Arduino.h>
#include <ArduinoJson.h>

namespace sked {

void begin();
void loop(uint32_t now);   // main loop: schedules checks, applies finished downloads
void updateNow();          // app button
void setAuto(bool on);
void addStatus(JsonObject o);  // fields for the app's state message

}  // namespace sked
