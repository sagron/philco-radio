#pragma once
// HTTPS front end (ESP32-P4 build): the app, the now-playing display and the guest remote over
// https://<name>.local (or your own domain), with sign-in, accounts, profiles and guest links.
//
// It sits in front of the radio's own web server (port 80, which keeps serving the WiiM its
// playlist, static clip and announcements): /api requests are passed to it over loopback with
// the caller's role checked (lib/core/link_proto.h), WebSocket commands are queued with the
// role, and every state push goes out to each screen with its own profiles' favorites added.
// Browsers that come in on port 80 are sent to HTTPS.
//
// On builds without PHILCO_SECURE (the ESP32-S3) these are no-ops.
#include <Arduino.h>

namespace secure {

void begin();          // after Wi-Fi is up (the self-signed certificate names the IP)
bool running();        // HTTPS is serving
size_t clientCount();  // WebSocket screens connected over HTTPS
void broadcastState(const String& stateJson);
void broadcastMusic(const char* musicJson);
// For the port-80 server: should this request be sent to HTTPS instead?
bool shouldRedirect(const String& url, bool fromLoopback);
String httpsUrl(const String& url);

}  // namespace secure
