#pragma once
// All slow network calls (WiiM, Radio Browser) run in their own task on core 0, so the
// knobs, dial motor and lights on core 1 never stall while a stream is starting.
#include <Arduino.h>

#include "wiim_client.h"

namespace net {

enum class JobType : uint8_t {
  PlayStation,  // s = Radio Browser UUID, s2 = fixed URL, n = WiiM preset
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

struct PlayResult {
  uint32_t seq = 0;  // increments with each finished PlayStation job
  bool ok = false;
  char name[64] = {0};
};

void begin(const char* wiimHost);
bool post(JobType type, const char* s = "", int32_t n = 0, const char* s2 = "");
void setVolume(int v);       // coalesced: only the latest value is sent
void setHost(const char* host);
void setPolling(bool on);    // poll WiiM status about every second while powered

WiimStatus lastStatus();     // copy of the most recent poll
PlayResult lastPlay();

}  // namespace net
