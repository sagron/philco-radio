#pragma once
// All slow network calls (WiiM, Radio Browser, internet check) run in their own task on
// core 0, so the knobs, dial motor and lights on core 1 never stall while a stream starts.
#include <Arduino.h>

#include <vector>

#include "wiim_client.h"

namespace net {

enum class JobType : uint8_t {
  PlayStation,  // see PlayRequest
  PlayUrl,      // s = URL
  SwitchMode,   // s = LinkPlay mode name
  Stop,
  Next,
  PlayPause,
  Prev,
  Mute,         // n = 0/1
  Treble,       // n = -10..10
  Bass,         // n = -10..10
  Sub,          // n = 0/1
  PairBluetooth,
  SetHost,      // s = new WiiM IP / host name
  Raw,          // s = any httpapi command for the WiiM (balance, sub settings...)
  Output,       // n = 1: room system (USB audio out), 0: the radio's speakers
  RoomScan,     // find other WiiM/LinkPlay players on the network
  RoomJoin,     // s = IP of a player to add to the radio's group
  RoomLeave,    // s = IP of a player to remove
  Announce,     // s = clip URL; plays it and waits for it to finish before the next job. n = 1:
                // unmute once it has taken over (what was playing was muted ahead of it)
  PresetScan,   // read the WiiM's saved presets (set up in the WiiM Home app)
  AmpFind,      // list every WiiM/LinkPlay player we can reach (mDNS, then a subnet search)
  Seek,         // n = position in the track, seconds
  HoldVolume,   // n = a volume to hold the amp at (an alert's, the announcements'), or -1: back to
                // the listening volume. Listening-volume changes meanwhile wait.
  AlertClip,    // s = clip URL; like Announce (n too), but silenceAlert() cuts it (and the rest of the alert) short
  AwaitAudio,   // n = ms: hold the queue until the amp is on and unmuted (power::audioReady), at most n
};

// Another WiiM/LinkPlay player found on the network.
// A preset saved on the WiiM (a station or playlist from one of its music services).
struct WiimPreset {
  int number = 0;
  String name, source;
};

// A player found by AmpFind.
struct AmpCandidate {
  String ip, name, id;
};

// Finding the amp. DHCP can move it, and it may be on another VLAN:
//  1. the saved address (IP or host name; names are looked up in DNS every time),
//  2. mDNS (_linkplay._tcp) — crosses VLANs only if the router repeats mDNS,
//  3. a quick search of our own subnet plus any subnets listed in Settings
//     (port 443 probe, then getStatusEx), which works across routed VLANs.
// It's matched by the uuid learned on first contact, so another WiiM in the house is never
// picked by mistake. Runs at boot and whenever the amp stops answering for 15 s.
String ampHost();                   // address in use now
String ampName();                   // the WiiM's own name, once it has answered
std::vector<AmpCandidate> ampCandidates();
uint32_t ampSeq();
bool ampBusy();
const char* ampHow();               // how the address was found (for the app)

struct Room {
  String name, ip;
  bool grouped = false;  // currently playing along with Shantyman
};

// A station to play. Candidate streams are tried in order until the WiiM reports it's
// playing: pinned URL, last stream that worked, Radio Browser UUID, then name search.
struct PlayRequest {
  int32_t preset = 0;   // WiiM preset (then nothing else is tried)
  String url;           // pinned stream URL
  String lastGood;      // last URL that played for this station
  String rbUuid;
  String searchName;    // Radio Browser name search (fallbacks)
  String searchTag;     // or a genre: Radio Browser tag search (most-listened first)
  int tagSkip = 0;      // skip that many genre results ("another one")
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
void silenceAlert();         // stop a weather alert's clips now (until the next alert)
bool clipsPending();         // an announcement clip is queued or playing
void setHost(const char* host);
void setPolling(bool on);    // poll WiiM status about every second while powered
void setIdleWatch(bool on);  // while not polling: check every 3 s anyway (to wake for a cast)
// A power cut: the WiiM is off. No polling, no search for it, and jobs for it are dropped until
// it's back (src/outage.cpp). The internet check carries on.
void setAmpAway(bool away);

WiimStatus lastStatus();     // copy of the most recent poll
PlayResult lastPlay();

// Internet reachability (checked every minute while WiFi is up). WiFi can be fine while
// the internet is down, and then no stream can play.
bool internetOk();
void checkInternetSoon();

// Multiroom: result of the last RoomScan (and of joins/leaves, which rescan).
std::vector<Room> rooms();
std::vector<WiimPreset> presets();  // result of the last PresetScan
uint32_t presetsSeq();
bool presetsBusy();
uint32_t roomsSeq();   // bumps when the list changes
bool roomsBusy();

}  // namespace net
