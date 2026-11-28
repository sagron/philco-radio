#pragma once
// Network settings. Saved in flash and edited from the phone, so you don't have to rebuild
// the firmware to change WiFi or the WiiM's address. include/secrets.h only supplies the
// first-boot defaults.
//
// If no WiFi is configured, or it can't connect for 45 s, the radio opens its own WiFi
// network "Philco-Setup" with a setup page (captive portal).
#include <Arduino.h>

namespace netcfg {

void load();
String ssid();
String password();
String wiimHost();     // IP or host name; empty = find it automatically
String wiimId();       // the WiiM's own uuid, learned on first contact (follows it to a new address)
String wiimSubnets();  // other subnets/VLANs to search, e.g. "192.168.20.0/24"
String uiPassword();

bool save(const String& ssid, const String& pass, const String& wiim, const String& uiPass);
void setWiimHost(const String& host);
void setWiimId(const String& id);
void setWiimSubnets(const String& list);
void clearWifi();  // next boot opens the setup network

bool hasWifi();

// Setup (access point) mode
void startSetupPortal();  // opens "Philco-Setup" alongside the home-network retries
void stopSetupPortal();   // home network is back: close it
bool inSetupPortal();
void loopSetupPortal();  // DNS for the captive portal

}  // namespace netcfg
