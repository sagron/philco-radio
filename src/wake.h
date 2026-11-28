#pragma once
// Wake to radio: at the set local time and days, the radio switches on to the chosen
// station, the volume rises slowly from silence, and a 60-minute sleep timer is set so it
// doesn't play all day. If the radio is already on, the alarm leaves it alone.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace wake {

void begin();               // applies the saved time zone
void applyTimeZone();       // after state.tz changes
void loop(uint32_t now);
void addStatus(JsonObject o);  // next alarm, local time

}  // namespace wake
