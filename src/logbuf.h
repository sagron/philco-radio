#pragma once
// The last few hundred log lines kept in memory, for the admin's Diagnostics page — once the
// radio is in the cabinet, its USB port is out of reach. Serial output carries on as before.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace logbuf {

void begin();
void add(const char* line);         // also usable directly
void linesJson(JsonArray out);      // oldest first
void diagJson(JsonObject out);      // uptime, memory, Wi-Fi, reset reason, version

}  // namespace logbuf
