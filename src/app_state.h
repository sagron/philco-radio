#pragma once
// The single source of truth. Knobs, buttons and the app change it; the dial, lights,
// amp and app reflect it. Owned by the main loop (core 1).
#include <Arduino.h>

#include <vector>

#include "bands.h"

enum class Source : uint8_t { Radio, Phono, Bluetooth, Usb, Network, Internet };

const char* sourceName(Source s);
bool sourceFromName(const char* n, Source& out);

struct SoundProfile {
  String name;
  int8_t treble = 0;  // -10..+10
  int8_t bass = 0;    // -10..+10 (sub level when the WiiM API allows it)
  bool subOn = true;
  uint8_t volCap = 100;
};

struct AppState {
  bool power = false;
  Source source = Source::Radio;
  philco::Band band = philco::Band::FM;
  uint32_t khz[philco::BAND_COUNT] = {1000, 9500, 98000};  // last frequency per band
  std::vector<uint32_t> favorites[philco::BAND_COUNT];

  int volume = 25;  // 0..100
  bool muted = false;
  int8_t treble = 0, bass = 0;
  bool subOn = true;
  uint8_t profile = 0;
  bool profileModified = false;
  uint8_t brightness = 180;  // dial lights 0..255
  String zip;                // for "find local stations" in the app
  String tz = "UTC0";        // POSIX time zone (for the alarm), e.g. "CST6CDT,M3.2.0,M11.1.0"
  String tzName = "UTC";     // what the app shows, e.g. "America/Chicago"

  // Wake to radio
  bool alarmOn = false;
  uint16_t alarmMinute = 7 * 60;  // local minutes since midnight
  uint8_t alarmDays = 0x3E;       // bit per weekday, bit 0 = Sunday
  uint8_t alarmBand = 2;          // FM
  uint32_t alarmKhz = 0;          // 0 = the band's last frequency
  uint8_t alarmVolume = 20;
  uint16_t alarmRampSec = 60;

  // Live (not saved)
  bool onStation = false;
  String stationName;
  String nowPlaying;
  bool streamError = false;
  bool streamFallback = false;  // playing a backup stream (the usual one failed)
  bool noInternet = false;      // WiFi up, internet down
  bool netOk = false;
  bool pairing = false;
  uint32_t pairingSince = 0;
  uint32_t profilePulseAt = 0;
  uint32_t sleepAt = 0;  // millis() when the sleep timer turns the radio off (0 = off)
  uint16_t sleepSet = 0; // minutes picked in the app (0 = off), for highlighting the choice

  uint32_t currentKhz() const { return khz[static_cast<int>(band)]; }
};

extern AppState state;
extern std::vector<SoundProfile> profiles;

// Mark state changed: schedules a flash save and an app broadcast.
void touchState(bool persist = true);
bool stateDirtyForBroadcast();
void stateLoad();
void stateSaveIfDue(uint32_t now);
void profilesLoad();
void profilesSave();
void applyProfile(uint8_t index);
