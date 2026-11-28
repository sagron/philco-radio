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
  String title, artist;
};

class WiimClient {
 public:
  void begin(const char* host) { host_ = host; }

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

  // Not yet confirmed for the Amp Pro — implemented as no-ops that log, until the bench
  // check finds the right commands (or we fall back to EQ presets).
  bool setTreble(int8_t v);               // VERIFY
  bool setBass(int8_t v);                 // VERIFY
  bool setSubEnabled(bool on);            // VERIFY
  bool startBluetoothPairing();           // VERIFY

 private:
  String host_;
};
