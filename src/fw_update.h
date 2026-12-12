#pragma once
// Firmware updates from the app. The radio checks this repo's latest GitHub release once a
// day (over HTTPS, certificate checked against Mozilla's root list) and the app offers the
// update; nothing installs until you tap Update. Installing writes the web app files and
// then the firmware, keeping your stations, dial calibration and sound profiles, and
// restarts.
#include <Arduino.h>
#include <ArduinoJson.h>

#include <utility>
#include <vector>

namespace fwupdate {

void begin();
void loop(uint32_t now);
void checkNow();
void install();
void setAuto(bool on);  // install new releases by themselves (3–5 am, radio off); default on
bool autoOn();
void setChannel(bool dev);  // follow development builds (every change to main) or stable releases
String lastError();  // why the last install failed ("" if it didn't), until dismissed
void clearError();
void addStatus(JsonObject o);
bool installing();
// Mozilla's root list (one copy in flash), for other verified HTTPS clients.
// Your files (stations, calibration, accounts, profiles, certificates, recorded clips), held in
// memory while a new filesystem image is written, then put back. If they don't all fit in memory,
// ok is false, nothing is held, and the web files mustn't be replaced (don't call restoreUserData).
struct Kept {
  bool ok = true;
  std::vector<std::pair<String, std::vector<uint8_t>>> files;
};
Kept keepUserData();
// False if a file couldn't be put back, even from the radio's own copy (it's logged).
bool restoreUserData(const Kept& k);

const uint8_t* caBundle();
size_t caBundleLen();

}  // namespace fwupdate
