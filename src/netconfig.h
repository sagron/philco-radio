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
String wiimHost();
String uiPassword();

bool save(const String& ssid, const String& pass, const String& wiim, const String& uiPass);
void setWiimHost(const String& host);
void clearWifi();  // next boot opens the setup network

bool hasWifi();

// Setup (access point) mode
void startSetupPortal();  // opens "Philco-Setup" alongside the home-network retries
void stopSetupPortal();   // home network is back: close it
bool inSetupPortal();
void loopSetupPortal();  // DNS for the captive portal

}  // namespace netcfg
