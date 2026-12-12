// The radio's connection to the home network: Wi-Fi, or the board's Ethernet port when a cable is in.
//
// Ethernet wins while it has an address: Wi-Fi steps aside (so the radio isn't on the network twice,
// with two addresses), and comes back by itself if the cable is unplugged. Everything that used to
// ask Wi-Fi "connected?" or "what's my address?" asks here instead.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>
#include <IPAddress.h>

namespace netlink {
// The board's BOOT button (admin password recovery, first 2 minutes after power-on) shares GPIO 35
// with Ethernet's TXD1, so the port can't run while BOOT is being listened for. With a saved Wi-Fi
// network the port starts once that window has closed (Wi-Fi covers the gap); with none it starts
// at once, and recovery uses the Volume + Tuning knobs instead of BOOT.
void begin(bool now);
void loop();        // starts a deferred port; hands over between Ethernet and Wi-Fi
// How the radio joins: by the strongest access point of the network, on 20 MHz channels. Call after
// each WiFi.mode() and before WiFi.begin().
void prepareWifi();
// Wi-Fi 6 (802.11ax): off by default, so the radio joins as Wi-Fi 4. Changing it rejoins.
bool wifi6();
void setWifi6(bool on);
const char* linkMode();  // what the current Wi-Fi link agreed to: "Wi-Fi 4", "Wi-Fi 6"…, or "" when not on Wi-Fi
// Preferred access point ("AA:BB:CC:DD:EE:FF", or "" for none: the strongest). Joined first whenever
// it's heard; the others only while it's gone, and the radio goes back to it when it returns.
bool setPreferredAp(const char* id);
// The network's access points the radio knows: id, channel, last signal, in use, preferred.
void apsJson(JsonArray out);
// Another network, from the app: findNetworks() searches in the background; joinNetwork() tries one
// (up to 30 s) and keeps it only if it joins, otherwise goes back to the one it was on. wifiJson()
// adds the saved network's name, the list and how the attempt went to the app's state; seq() moves
// when any of that changes.
void findNetworks();
bool joinNetwork(const String& ssid, const String& pass);
void wifiJson(JsonObject state);
uint32_t seq();
bool portOn();      // the Ethernet port is running (GPIO 35 is Ethernet's, not BOOT's)
bool up();          // on the home network, either way
bool wired();       // on it through Ethernet
IPAddress ip();     // this radio's address (0.0.0.0 when not up)
IPAddress mask();
const char* kind();  // "ethernet", "wifi" or "none"
}  // namespace netlink
