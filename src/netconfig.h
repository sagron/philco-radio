#pragma once
// Network settings. Saved in flash and edited from the phone, so you don't have to rebuild
// the firmware to change WiFi or the WiiM's address. include/secrets.h only supplies the
// first-boot defaults.
//
// If no WiFi is configured, or it can't connect for 45 s, the radio opens its own WiFi
// network "Shantyman-Setup" with a setup page (captive portal).
#include <vector>
#include <Arduino.h>

namespace netcfg {

void load();
String ssid();
String password();
String wiimHost();     // IP or host name; empty = find it automatically
String wiimId();       // the WiiM's own uuid, learned on first contact (follows it to a new address)
String wiimSubnets();  // other subnets/VLANs to search, e.g. "192.168.20.0/24"
String uiPassword();
String hostName();     // name asked for on the network: set by hand, or the radio's name ("Den" → shantyman-den), or "shantyman"
bool hostFollowsName();  // not set by hand
// The name the radio gives the router (what UniFi and the like list): hostName() with a capital
// first letter ("Shantyman", "Shantyman-den"). Name lookups ignore case, so it still answers to
// shantyman; the .local address and the certificate keep the lowercase form.
String deviceName();
void setRadioName(const String& name);  // the radio's (voice) name changed
bool takeNameChanged();  // true once when the name to answer to changed because the radio was renamed
String liveHostName();   // what mDNS actually answers to: "shantyman-den-2" if another radio already had it
void startMdns();        // (re)start mDNS on hostName(), advertising HTTPS on 443

bool save(const String& ssid, const String& pass, const String& wiim, const String& uiPass);
void setWiimHost(const String& host);
void setWiimId(const String& id);
void setWiimSubnets(const String& list);
bool setHostName(const String& name);  // letters, digits and '-', 1-32 long; false if not valid
// A network joined from the app (it has already worked): saved without the setup's other parts.
void saveWifi(const String& ssid, const String& pass);
void clearWifi();  // next boot opens the setup network

bool hasWifi();

// Setup (access point) mode
void startSetupPortal();  // opens "Shantyman-Setup" alongside the home-network retries
void stopSetupPortal();   // home network is back: close it
bool inSetupPortal();
// After Save on the setup page: join the home Wi-Fi now, keeping the setup network up so the
// phone can be shown the radio's address. held = keep it open even though the home Wi-Fi is up.
void joinFromSetup();
bool takeFreshSetup();
// "Let my phone find the radio online" (setup page checkbox, on unless unticked).
void setFindMe(bool on);
bool findMeAllowed();
// The radio's address on the home network, remembered across restarts. noteIp() records the
// current one and returns true when it differs from the last (a new DHCP lease).
bool noteIp(const String& ip);
String oldIp();          // the address before the change, until the admin dismisses the notice
void clearIpNotice();
bool takeIpChanged();    // true once after a change (for "find my radio")  // true once after the setup page saved Wi-Fi (for "find my radio")
void holdPortal(bool held);
bool portalHeld();
void loopSetupPortal();  // the setup page's network list (scanned a channel at a time)

// The Wi-Fi networks the radio has seen while the setup network is up, for the setup page: each
// name once at its strongest, strongest first, the setup network itself and hidden ones left out.
// `scanning` is true while a full scan ("Look again") is still running.
struct SeenNet {
  String ssid;
  int rssi;
  bool lock;
};
std::vector<SeenNet> seenNetworks(bool& scanning);
void lookAgain();  // forget the list and scan every channel now

}  // namespace netcfg
