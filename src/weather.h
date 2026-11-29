#pragma once
// Current weather for the radio's own location (beside the clock) and for the content location
// picked on the screens (the place bar), from Open-Meteo: free, no key, HTTPS. Refreshed every
// 30 minutes and whenever either place changes; the screens convert °C to °F themselves.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace weather {

void loop(uint32_t now);
void addState(JsonObject o);  // {sys:{t,code,day,off}, here:{…}} — whichever are known

}  // namespace weather
