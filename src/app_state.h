#pragma once
// The single source of truth. Knobs, buttons and the app change it; the dial, lights,
// amp and app reflect it. Owned by the main loop (core 1).
#include <Arduino.h>
#include <ArduinoJson.h>

#include <vector>

#include "bands.h"
#include "ambient.h"
#include "config.h"

// Tv: an outside input (a TV, console or computer) on the streamer's optical, HDMI ARC, coaxial or second
// line input; offered only when Setup says which one is wired (state.tvInput). New sources go at the end
// (the number is saved).
enum class Source : uint8_t { Radio, Phono, Bluetooth, Usb, Network, Internet, Tv };

const char* sourceName(Source s);
bool sourceFromName(const char* n, Source& out);

struct SoundProfile {
  String name;
  int8_t treble = 0;  // -10..+10
  int8_t bass = 0;    // -10..+10 (sub level when the WiiM API allows it)
  bool subOn = true;
  uint8_t volCap = 100;
};

// Default light colors per mode, 0xRRGGBBWW: {dial, cabinet}. FM leans amber; phono,
// Bluetooth and other sources get a dim warm glow; with the radio off the dial is dark by default.
static constexpr uint32_t LED_COLOR_DEFAULTS[7][2] = {
    {0x281200C8, 0x000000FF}, {0x000000FF, 0x000000FF}, {0x000000FF, 0x000000FF},
    {0x0000003C, 0x000000FF}, {0x0000003C, 0x000000FF}, {0x0000003C, 0x000000FF},
    {0x00000000, 0x000000FF}};

// The lights have two looks: one shown while the radio is on, one while it's off (a dim nightlight,
// or nothing). The light fields of AppState hold the one showing, which is what the app, voice and
// scenes change; the other waits in AppState::otherLook and they trade places when the radio turns
// on or off (lightsShowFor). Zeroed before filling, so two looks compare with memcmp.
struct LightLook {
  uint8_t version = 1;
  uint8_t brightness, drawerBright;
  bool drawerLight;
  uint32_t color[7][2];
  uint8_t fx[7], amt[7], spd[7];
  struct Zone { bool on; uint8_t bright; uint32_t color; uint8_t fx, amt, spd; } amb[shantyman::LIGHT_ZONES];
};

struct AppState {
  bool power = false;
  Source source = Source::Radio;
  shantyman::Band band = shantyman::Band::FM;
  uint32_t khz[shantyman::BAND_COUNT] = {1000, 9500, 98000};  // last frequency per band
  std::vector<uint32_t> favorites[shantyman::BAND_COUNT];

  int volume = 25;  // 0..100
  bool muted = false;
  int8_t treble = 0, bass = 0;
  bool subOn = true;
  uint8_t profile = 0;
  bool profileModified = false;
  uint8_t brightness = 180;  // dial lights 0..255
  bool drawerLight = true;   // phono drawer light when the drawer is open
  uint8_t drawerBright = 160;
  uint8_t tunerBands = 0x07;  // Stage 2 receiver: bit per band (AM, SW, FM) played over the air; 0 = streams
  uint16_t ledSw = LED_SW_COUNT, ledAm = LED_AM_COUNT, ledDrawer = LED_DRAWER_COUNT;  // LED layout
  // Back-wall glow, after the drawer on the strip (0 = not fitted): left side, top, right side.
  // Light zones (src/ambient.h): the owner's own strips and lamps, after the dial and drawer on the chain.
  AmbientLight amb[AMB_COUNT];
  uint16_t ambLeds(int a) const { return a >= 0 && a < AMB_COUNT && amb[a].used && amb[a].out == AmbOut::Strip ? amb[a].leds : 0; }
  // Light colors per mode, 0xRRGGBBWW: [mode][0] dial, [mode][1] cabinet (drawer) light.
  // Modes: FM, AM, SW, Phono, Bluetooth, Other (internet, USB, network), Radio off.
  uint32_t ledColor[7][2];  // set from LED_COLOR_DEFAULTS at start-up
  LightLook otherLook;      // the look not showing (see LightLook)
  bool lookIsOn = false;    // the look showing is the radio's on look
  uint8_t ledFx[7] = {};      // dial effect per mode (shantyman::LightFx), same modes as ledColor
  uint8_t ledFxAmt[7] = {60, 60, 60, 60, 60, 60, 60};  // effect strength, 0..100
  uint8_t ledFxSpeed[7] = {50, 50, 50, 50, 50, 50, 50};  // effect speed, 0..100 (50 normal)
  uint8_t ledRev = 0;  // dial and drawer reversed: bit 0 SW, 1 AM, 2 drawer (light zones keep their own)

  // Speaker setup (sent to the WiiM)
  int8_t balance = 0;        // -100 (left) .. +100 (right)
  uint8_t channelMode = 0;   // 0 stereo, 1 left only, 2 right only, 3 mono
  uint8_t subCross = 80;     // sub crossover, Hz (30..250)
  bool subPhase180 = false;
  int16_t subDelay = 0;      // ms (-200..200), lines the sub up with the main speakers
  bool bassToMains = false;  // also send bass to the main speakers (no low-cut on them)
  // Room audio system
  bool roomOutput = false;   // audio out the WiiM's USB audio out (to a receiver) instead of the speakers
  bool hasPhono = true;      // a turntable is connected (no: Phono is hidden everywhere)
  bool hasSub = true;        // a subwoofer is connected (no: sub controls hidden, full range to the mains)
  uint8_t usbDrive = 0;      // not saved: 0 not checked yet, 1 no drive (or no music on it), 2 a drive with music
  int16_t mediaServers = -1; // not saved: media servers found on the network, -1 not looked yet
  uint8_t tvInput = 0;       // where a TV comes in: 0 none (no TV source), 1 optical, 2 HDMI ARC, 3 coaxial, 4 second line in
  bool fixedVolume = false;  // while on the room system: full level, the receiver sets loudness
  // Music played straight to the WiiM ("Hey Google, play jazz on Shantyman", AirPlay, Spotify…)
  bool castWake = true;      // the radio turns on for it
  String profileDefault;    // the sound profile chosen when the selected one is tapped ("" = the first)
  uint8_t castOffMin = 15;   // …and off again this long after it stops (if it turned on for it)
  String castFrom;           // what's playing to it now ("Google Cast"), "" = the radio's own sources
  bool castWoke = false;     // turned on for a cast (and nobody has used it since)
  String wiimName;           // the speaker name last set from the app (Google Home / Alexa)
  // Accessibility
  // Guests: a link (QR code) that opens the display page with limited controls, no password.
  bool guestOn = true;           // guest links work at all
  bool guestOpen = false;        // false (default): guests need the code in the QR; true: anyone on the Wi-Fi
  uint8_t guestMaxVol = 70;      // guests can't turn it up past this
  uint8_t guestHours = 24;       // how long a guest QR code works from when it was shown (guestlinks); 0 = no end
  uint8_t volStep = 1;           // volume change per knob click or −/+ tap, 1..10
  bool announce = false;         // speak the mode when it changes ("A.M. Radio")
  bool announceOnPower = false;  // also when switching on
  bool announceEvents = false;   // also say power, volume, mute, sleep timer, pairing and lights changes
  uint8_t announceVol = 35;      // every announcement's own volume (0-100), whatever the listening volume
  String announceVoice = "el_hostess40s";  // folder under /announce/ (announce::VOICES), or a downloaded voice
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
  bool localStation = false;    // playing the automatic local station for this frequency
  uint8_t internetIdx = 0;      // last station picked on the Internet tab
  String nowPlaying;
  String npTitle, npArtist, npAlbum, npArt;  // the same, in parts, for the now-playing display
  bool npFromRds = false;  // over the air on FM: the song comes from the station's RDS RadioText
  String rdsPty;           // the FM station's programme type ("Classic Rock"), "" if none
  uint32_t npPosMs = 0, npDurMs = 0;          // track position and length (0 length = none/live)
  bool npPlaying = false;                     // the WiiM reports "play" (not paused/stopped)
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
bool lightsShowFor(bool on);
LightLook captureLightLook();               // the look showing now
void applyLightLook(const LightLook& l);    // show this look (pushes it to the lights)
void lookToJson(const LightLook& l, JsonObject o);         // backups: the look not showing
void lookFromJson(JsonObjectConst o, LightLook& l);        // fields left out keep l's  // show the on or off look (the other is kept); false if it was already showing
void stateSaveIfDue(uint32_t now);
void profilesLoad();
void profilesSave();
void applyProfile(uint8_t index);
