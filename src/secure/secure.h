#pragma once
// HTTPS front end (ESP32-P4 build): the app, the now-playing display and the guest remote over
// https://<name>.local (or your own domain), with sign-in, accounts, profiles and guest links.
//
// It is the radio's only open port (443). The radio's own web server listens on the loopback
// address behind it: /api requests are passed to it with the caller's role checked
// (lib/core/link_proto.h), WebSocket commands are queued with the role, and every state push
// goes out to each screen with its own profiles' favorites added.
//
#include <Arduino.h>
#include <ArduinoJson.h>

namespace secure {

void begin();          // after Wi-Fi is up (the self-signed certificate names the IP)
bool running();        // HTTPS is serving
size_t clientCount();  // WebSocket screens connected over HTTPS
void broadcastState(const String& stateJson);
void broadcastMusic(const char* musicJson);
// A new certificate was installed (automatic renewal): restart the HTTPS server with it.
void reloadCertificate();
// Backup file: accounts, profiles, automatic-certificate settings and the certificate.
void backupInto(JsonObject out);
bool restoreFrom(JsonVariantConst in);
// Alerts for admins (certificate expiring or failing to renew).
void addAlerts(JsonArray out);
// The board's BOOT button was held: for 15 minutes the sign-in page offers to set a new admin
// password (someone is standing at the radio).
void startRecovery();
void endGuestSessions(bool namedLinksToo);  // the daily code's guests (new code), or every guest (guest access off)
void endLinkSessions(const String& link);   // guests from one named link (removed or expired)

}  // namespace secure
