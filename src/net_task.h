#pragma once
// All slow network calls (WiiM, Radio Browser, internet check) run in their own task on
// core 0, so the knobs, dial motor and lights on core 1 never stall while a stream starts.
#include <Arduino.h>

#include "wiim_client.h"

namespace net {

enum class JobType : uint8_t {
  PlayStation,  // see PlayRequest
  PlayUrl,      // s = URL
  SwitchMode,   // s = LinkPlay mode name
  Stop,
  Next,
  Prev,
  Mute,         // n = 0/1
  Treble,       // n = -10..10
  Bass,         // n = -10..10
  Sub,          // n = 0/1
  PairBluetooth,
  SetHost,      // s = new WiiM IP / host name
};

// A station to play. Candidate streams are tried in order until the WiiM reports it's
// playing: pinned URL, last stream that worked, Radio Browser UUID, then name search.
struct PlayRequest {
  int32_t preset = 0;   // WiiM preset (then nothing else is tried)
  String url;           // pinned stream URL
  String lastGood;      // last URL that played for this station
  String rbUuid;
  String searchName;    // Radio Browser name search (fallbacks)
};

struct PlayResult {
  uint32_t seq = 0;     // increments with each finished PlayStation job
  bool ok = false;
  bool fallback = false;  // a stream other than the first candidate played
  char name[64] = {0};
  char url[400] = {0};  // the stream that played
};

void begin(const char* wiimHost);
bool post(JobType type, const char* s = "", int32_t n = 0);
bool play(const PlayRequest& r);
void setVolume(int v);       // coalesced: only the latest value is sent
void setHost(const char* host);
void setPolling(bool on);    // poll WiiM status about every second while powered

WiimStatus lastStatus();     // copy of the most recent poll
PlayResult lastPlay();

// Internet reachability (checked every minute while WiFi is up). WiFi can be fine while
// the internet is down, and then no stream can play.
bool internetOk();
void checkInternetSoon();

}  // namespace net
