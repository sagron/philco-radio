#pragma once
// Home Assistant over MQTT (discovery): the radio appears as a device with Power, Volume,
// Mute and Source controls and Station / Now playing sensors. The radio connects out to your
// broker (e.g. the Mosquitto add-on), so it still opens no ports of its own.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace ha {

void begin();
void loop(uint32_t now);
// Settings from the app: {on, host, port, user, pass ("" keeps), tls, prefix}
void configure(JsonVariantConst d);
void addStatus(JsonObject o);  // settings (no password) + connected / last error
void exportJson(JsonObject o);  // for the backup file (with the password); restore with configure()

}  // namespace ha
