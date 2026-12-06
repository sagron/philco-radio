#pragma once
// Spoken mode announcements (Setup → Settings → Accessibility): when the mode changes, the
// WiiM plays a short clip ("A.M. Radio", "Phonograph"...) before the station or input starts.
// The radio serves the clips itself, always at /announce/<id>.mp3: a recording uploaded from the
// app (/announce/custom/<id>.mp3) if there is one, else the chosen voice's clip,
// data/announce/<voice>/<id>.mp3 (Kokoro neural voices from tools/gen_announcements.py, plus
// "classic", the old espeak placeholder from tools/gen_announcements.sh).
#include <Arduino.h>
#include <ArduinoJson.h>

namespace announce {

// Clip ids: am sw fm phono bluetooth usb network internet
void mode(const char* id);       // announce if enabled (no-op otherwise)
void preview(const char* id);    // play a clip now, enabled or not
void powerOn();                  // announce the mode shortly after switching on (if enabled)
// A weather alert: the alert tone, then the spoken clip (wx_alerts.h), at the alert volume.
// net::silenceAlert() cuts it short.
void alert(const char* clipId, int volume);
void loop();
const char* idForBand(int band);
const char* idForSource(int source);
bool validId(const char* id);
bool validVoice(const char* voice);
String clipPath(const char* id);  // custom if uploaded, else the chosen voice's (or the default voice's)
void addStatus(JsonObject o);

}  // namespace announce
