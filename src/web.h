#pragma once
// Local web app at http://philco.local: static UI from LittleFS, a WebSocket for live
// two-way sync, and a small REST API for the station table and calibration.
#include <Arduino.h>

namespace web {

void begin(const char* password, bool setupMode);
void loop(uint32_t now);  // pushes state to all clients when it changes

}  // namespace web
