#pragma once
// Matter (local control from Alexa, Google, Apple Home and Home Assistant, with no cloud): only in
// the shantyman-matter build (SHANTYMAN_MATTER). Alexa has no speaker device type, so the radio
// shows up as a dimmable plug (on/off = power, level = volume), plus an on/off plug per source
// ("Shantyman FM", "Shantyman Phono"…). See claude/matter-findings.md in the project.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace matter {

void begin();               // after Wi-Fi is up
void loop(uint32_t now);    // keep the endpoints in step with the radio
void stateJson(JsonObject o);  // {on, paired, code, qr}: shown in Setup until it's paired
void forget();              // leave every Matter home (it can be paired again)

}  // namespace matter
