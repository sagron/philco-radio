#pragma once
// WiiM Amp Pro control over the LinkPlay HTTP API:
//   https://<ip>/httpapi.asp?command=<cmd>
// The amp uses a self-signed certificate, so TLS verification is skipped (local LAN only).
//
// Commands marked VERIFY are from LinkPlay docs/community notes and need a bench check
// (plan Phase 3.5) — try them from a laptop browser first.
#include <Arduino.h>

struct WiimStatus {
  bool valid = false;
  int volume = 0;
  bool muted = false;
  int mode = 0;         // LinkPlay "mode" (e.g. 10 network, 40 line-in, 41 Bluetooth) VERIFY
  String status;        // "play", "stop", "pause", "load"
  String vendor;        // the app playing, when the firmware says (e.g. Chromecast)   VERIFY
  String title, artist;
  String album, art;    // from getMetaInfo, fetched when the title changes
  uint32_t posMs = 0;   // curpos: position in the track, ms   VERIFY per source (Bluetooth may report 0)
  uint32_t durMs = 0;   // totlen: track length, ms (0 = unknown or live)
};

class WiimClient {
 public:
  void begin(const char* host) { host_ = host; }
  const String& host() const { return host_; }

  bool command(const String& cmd, String* response = nullptr);

  bool playUrl(const String& url);        // setPlayerCmd:play:<url>
  bool playPreset(uint8_t n);             // MCUKeyShortClick:<n>        VERIFY
  bool setVolume(int v);                  // setPlayerCmd:vol:<0-100>
  bool setMute(bool m);                   // setPlayerCmd:mute:<0|1>
  bool stop();                            // setPlayerCmd:stop
  bool next();                            // setPlayerCmd:next
  bool prev();                            // setPlayerCmd:prev
  bool switchMode(const char* mode);      // setPlayerCmd:switchmode:<line-in|bluetooth|udisk|wifi> VERIFY
  bool getStatus(WiimStatus& out);        // getPlayerStatus
  bool getMeta(WiimStatus& out);          // getMetaInfo -> album, albumArtURI   VERIFY
  bool playPause();                       // setPlayerCmd:onepause (toggles)    VERIFY
  bool seek(uint32_t sec);                // setPlayerCmd:seek:<seconds>        VERIFY

  // Undocumented commands, reverse-engineered by the community (pywiim, wiim-extended-http-api)
  // and confirmed on other WiiM models. VERIFY on the Amp Pro.
  bool setTreble(int8_t v);               // no tone command known yet: logs only
  bool setBass(int8_t v);                 // sub level, dB: setSubLPF:level:<-15..15>
  bool setSubEnabled(bool on);            // setSubLPF:status:<0|1>
  bool setBalance(float b);               // setChannelBalance:<-1.0..1.0>
  bool setChannelMode(int m);             // setChannelMode:<0 stereo|1 left|2 right|3 mono>
  bool setSubParam(const char* name, int v);  // setSubLPF:<cross|phase|sub_delay|main_filter>:<v>
  bool getOutputMode(int& hardware);      // getNewAudioOutputHardwareMode -> "hardware"
  bool setOutputMode(int hardware);       // setAudioOutputHardwareMode:<n> (8 = USB out)
  bool startBluetoothPairing();           // VERIFY

  // Another LinkPlay device on the LAN (multiroom).
  static bool commandTo(const String& host, const String& cmd, String* response = nullptr);

 private:
  String host_;
};
