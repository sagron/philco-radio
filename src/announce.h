#pragma once
// Spoken mode announcements (Setup → Settings → Accessibility): when the mode changes, the
// WiiM plays a short clip ("A.M. Radio", "Phonograph"...) before the station or input starts.
// The radio serves the clips itself: data/announce/<id>.mp3 (placeholder voice made by
// tools/gen_announcements.sh), or a recording uploaded from the app (/announce/custom/<id>.mp3).
#include <Arduino.h>
#include <ArduinoJson.h>

namespace announce {

// Clip ids: am sw fm phono bluetooth usb network internet
void mode(const char* id);       // announce if enabled (no-op otherwise)
void preview(const char* id);    // play a clip now, enabled or not
void powerOn();                  // announce the mode shortly after switching on (if enabled)
void loop();
const char* idForBand(int band);
const char* idForSource(int source);
bool validId(const char* id);
String clipPath(const char* id);  // custom if uploaded, else the built-in one
void addStatus(JsonObject o);

}  // namespace announce
