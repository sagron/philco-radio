#pragma once
// Local web app at http://shantyman.local: static UI from LittleFS, a WebSocket for live
// two-way sync, and a small REST API for the station table and calibration.
#include <Arduino.h>

namespace web {

void begin(const char* password);
void loop(uint32_t now);  // pushes state to all clients when it changes

// For the HTTPS front end (secure/): queue a command with the sender's role, and the
// credentials a proxied request uses on this radio's own (port 80) web server.
void enqueueCommand(const char* json, uint8_t role, const char* profiles = "");  // role: shantyman::Role as a number;
                                                                          // profiles: whose own scenes/moods ("p1,p2")
String password();
String guestToken();
// The state for guests: the full state minus what only the household should see (the guest
// passcode, the radio's location and address, alerts, firmware, voice and Home Assistant
// settings, the amp's network details).
String guestStateJson(const String& full);
// The full state as the live connection sends it, made on the main loop (any task may call this;
// it waits up to 2 s for a fresh copy). Empty if the radio is too busy.
String stateSnapshot();
// Address the WiiM uses to fetch files from this radio (static clip, announcements, the
// library queue): https://<ip><path> (port 443 only).
String selfUrl(const String& path);
// Send a message to every open app (local and through the HTTPS front end).
void broadcast(const String& js);

}  // namespace web
