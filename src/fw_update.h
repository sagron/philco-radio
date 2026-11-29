#pragma once
// Firmware updates from the app. The radio checks this repo's latest GitHub release once a
// day (over HTTPS, certificate checked against Mozilla's root list) and the app offers the
// update; nothing installs until you tap Update. Installing writes the web app files and
// then the firmware, keeping your stations, dial calibration and sound profiles, and
// restarts.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace fwupdate {

void begin();
void loop(uint32_t now);
void checkNow();
void install();
void addStatus(JsonObject o);
bool installing();
// Mozilla's root list (one copy in flash), for other verified HTTPS clients.
const uint8_t* caBundle();
size_t caBundleLen();

}  // namespace fwupdate
