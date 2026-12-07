#pragma once
// Spoken mode announcements (Setup → Settings → Accessibility): when the mode changes, the
// WiiM plays a short clip ("A.M. Radio", "Phonograph"...) before the station or input starts.
// The radio serves the clips itself, always at /announce/<id>.mp3: a recording uploaded from the
// app (/announce/custom/<id>.mp3) if there is one, else the chosen voice's clip,
// data/announce/<voice>/<id>.mp3 (two voices made with ElevenLabs, tools/gen_elevenlabs.py, each
// with its own weather alerts), or a downloaded voice's (src/downloads.cpp: on the SD card or in
// the radio's extras space). Anything a voice lacks comes from the default voice.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>

#include <memory>

namespace announce {

// Clip ids: am sw fm phono bluetooth usb network internet tv, the EVENTS, and the weather alerts
// Every announcement plays at its own volume (state.announceVol), whatever the listening volume,
// and is heard even while the radio is muted.
void mode(const char* id);       // announce if enabled (no-op otherwise)
void preview(const char* id);    // play a clip now, enabled or not; what was playing carries on after
void powerOn();                  // "Power on", and the mode, once the amp is ready (if enabled)
// Other changes (power-on, mute-on, vol-up... the EVENTS in announce.cpp), if "Announce other
// changes" is on and the clip exists: said over what's playing, which carries on after (resume).
// True if it's said.
bool event(const char* id, bool resume = true);
bool powerOff();                 // "Power off": true if said, then switch off in afterClips()
void sleepSet(int minutes);      // the sleep timer was set (0 = off)
void volumeChanged(int before);  // said as up or down once the volume stops changing
void afterClips(void (*fn)());   // run fn once the clips queued now have played (now if none)
void cancelAfter();
// A frequency read out ("ninety-eight point seven F.M."), joined from the voice's units: at the
// announcement volume like the rest. Not tied to tuning yet. False if the voice can't say it.
bool frequency(int band, uint32_t khz, bool resume = true);
// The WAV the radio serves for a reading's id ("f-fm-98700", at /announce/f-fm-98700.wav), in
// PSRAM; nullptr if it can't be put together.
std::shared_ptr<uint8_t> reading(const char* id, size_t& len);
// Changes the radio makes by itself (an alert switching it on, the alarm, the sleep timer running
// out, a cast ending) say nothing while one of these is in scope.
struct Quiet {
  Quiet();
  ~Quiet();
};
// A weather alert: the alert tone, then the spoken clip (wx_alerts.h), at the alert volume.
// net::silenceAlert() cuts it short.
void alert(const char* clipId, int volume);
void loop();
const char* idForBand(int band);
const char* idForSource(int source);
bool validId(const char* id);
bool validVoice(const char* voice);  // built in, or downloaded
const char* defaultVoice();
const char* savedVoice(const char* saved);  // a saved choice, or the default if it's empty or retired
// The file a clip plays from: custom if uploaded, else the chosen voice's (or the default voice's).
// Returns its file system (LittleFS, the SD card or the extras space) and sets path.
fs::FS& clipFile(const char* id, String& path);
void addStatus(JsonObject o);

}  // namespace announce
