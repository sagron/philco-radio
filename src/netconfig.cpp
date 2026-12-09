#include "netconfig.h"

#include "config.h"

#include <DNSServer.h>
#include <Preferences.h>
#include <WiFi.h>

#include <mutex>
#include <ESPmDNS.h>
#include <mdns.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

namespace netcfg {

static String s_ssid, s_pass, s_wiim, s_ui, s_wiimId, s_subnets, s_host;
static bool portal = false;
static std::mutex mu;  // the net task updates the WiiM fields while the web server reads them
static DNSServer dns;

static bool isPlaceholder(const char* v) { return !v || !*v || strncmp(v, "your-", 5) == 0; }

static String slugName(const String& name);
static String s_fromName;  // the radio's name, slugged
void load() {
  {  // the radio's name lives with the voice settings; read it now so the first DHCP request uses it
    Preferences c;
    c.begin("cloud", true);
    String n = slugName(c.getString("name", ""));
    c.end();
    std::lock_guard<std::mutex> l(mu);
    if (s_fromName.isEmpty()) s_fromName = n;
  }
  Preferences p;
  p.begin("net", true);
  s_ssid = p.getString("ssid", isPlaceholder(WIFI_SSID) ? "" : WIFI_SSID);
  s_pass = p.getString("pass", isPlaceholder(WIFI_SSID) ? "" : WIFI_PASSWORD);
  s_wiim = p.getString("wiim", isPlaceholder(WIIM_HOST) ? "" : WIIM_HOST);
  s_wiimId = p.getString("wiimId", "");
  s_subnets = p.getString("subnets", "");
  s_host = p.getString("host", "");  // set by hand in the app; "" = follow the radio's name
  s_ui = p.getString("ui", UI_PASSWORD);
  p.end();
}

String ssid() { return s_ssid; }
String password() { return s_pass; }
String wiimHost() {
  std::lock_guard<std::mutex> l(mu);
  return s_wiim;
}
String wiimId() {
  std::lock_guard<std::mutex> l(mu);
  return s_wiimId;
}
String wiimSubnets() {
  std::lock_guard<std::mutex> l(mu);
  return s_subnets;
}
String uiPassword() { return s_ui; }
bool hasWifi() { return !s_ssid.isEmpty(); }

bool save(const String& ssid, const String& pass, const String& wiim, const String& uiPass) {
  if (ssid.isEmpty()) return false;
  Preferences p;
  p.begin("net", false);
  p.putString("ssid", ssid);
  p.putString("pass", pass);
  if (!wiim.isEmpty()) p.putString("wiim", wiim);
  if (!uiPass.isEmpty()) p.putString("ui", uiPass);
  p.putBool("fresh", true);  // "find my radio" for an hour after the restart
  p.end();
  load();
  return true;
}

void setWiimHost(const String& host) {
  Preferences p;
  p.begin("net", false);
  p.putString("wiim", host);
  p.end();
  std::lock_guard<std::mutex> l(mu);
  s_wiim = host;
}

static void putStr(const char* key, const String& v) {
  Preferences p;
  p.begin("net", false);
  p.putString(key, v);  // settings: callers of putStr()
  p.end();
}
void setWiimId(const String& id) {
  putStr("wiimId", id);
  std::lock_guard<std::mutex> l(mu);
  s_wiimId = id;
}
// The radio's name ("Den", "Kitchen radio") as a network name: shantyman-den.local, shantyman-kitchen-radio.local.
static String slugName(const String& name) {
  String out;
  for (char c : name) {
    c = tolower((unsigned char)c);
    if (isalnum((unsigned char)c)) out += c;
    else if (out.length() && !out.endsWith("-")) out += '-';
    if (out.length() >= 32) break;
  }
  while (out.endsWith("-")) out.remove(out.length() - 1);
  // Prefixed so it can't clash with other things on the network (a printer called "kitchen"):
  // "Den" → shantyman-den, "Shantyman" or "Shantyman kitchen" stay shantyman / shantyman-kitchen.
  if (out.isEmpty() || out == MDNS_NAME) return MDNS_NAME;
  if (!out.startsWith(String(MDNS_NAME) + "-")) out = String(MDNS_NAME) + "-" + out;
  if (out.length() > 40) out.remove(40);
  while (out.endsWith("-")) out.remove(out.length() - 1);
  return out;
}
static volatile bool nameMoved = false;
void setRadioName(const String& name) {
  String n = slugName(name);
  std::lock_guard<std::mutex> l(mu);
  if (n == s_fromName) return;
  bool was = !s_fromName.isEmpty();
  s_fromName = n;
  if (was && s_host.isEmpty()) nameMoved = true;  // following the name: answer to the new one
}
bool takeNameChanged() {
  bool c = nameMoved;
  nameMoved = false;
  return c;
}
String hostName() {
  std::lock_guard<std::mutex> l(mu);
  if (!s_host.isEmpty()) return s_host;
  return s_fromName.isEmpty() ? String(MDNS_NAME) : s_fromName;
}
bool hostFollowsName() {
  std::lock_guard<std::mutex> l(mu);
  return s_host.isEmpty();
}

bool setHostName(const String& in) {
  String n = in;
  n.trim();
  n.toLowerCase();
  if (n.endsWith(".local")) n.remove(n.length() - 6);
  if (n.isEmpty()) {  // back to following the radio's name
    Preferences p;
    p.begin("net", false);
    p.remove("host");
    p.end();
    std::lock_guard<std::mutex> l(mu);
    s_host = "";
    return true;
  }
  if (n.length() > 32 || n[0] == '-' || n[n.length() - 1] == '-') return false;
  for (char c : n)
    if (!isalnum((unsigned char)c) && c != '-') return false;
  putStr("host", n);
  std::lock_guard<std::mutex> l(mu);
  s_host = n;
  return true;
}

void setWiimSubnets(const String& list) {
  putStr("subnets", list);
  std::lock_guard<std::mutex> l(mu);
  s_subnets = list;
}

void clearWifi() {
  Preferences p;
  p.begin("net", false);
  p.remove("ssid");
  p.remove("pass");
  p.end();
  s_ssid = "";
  s_pass = "";
}

static String lastIp;
static String oldCache;
static bool oldLoaded = false;
static volatile bool ipChanged = false;
bool noteIp(const String& ip) {
  std::lock_guard<std::mutex> l(mu);
  if (ip.isEmpty() || ip == "0.0.0.0" || ip == lastIp) return false;
  Preferences p;
  p.begin("net", false);
  String before = p.getString("ip", "");
  bool changed = before.length() && before != ip;
  p.putString("ip", ip);
  if (changed) p.putString("ipOld", before);
  p.end();
  if (changed) oldCache = before, oldLoaded = true;
  lastIp = ip;
  if (changed) ipChanged = true;
  return changed;
}
String oldIp() {  // read on every state update, so cached
  std::lock_guard<std::mutex> l(mu);
  if (!oldLoaded) {
    Preferences p;
    p.begin("net", true);
    oldCache = p.getString("ipOld", "");
    p.end();
    oldLoaded = true;
  }
  return oldCache;
}
void clearIpNotice() {
  std::lock_guard<std::mutex> l(mu);
  Preferences p;
  p.begin("net", false);
  p.remove("ipOld");
  p.end();
  oldCache = "";
  oldLoaded = true;
}
bool takeIpChanged() {
  bool c = ipChanged;
  ipChanged = false;
  return c;
}

static int8_t findOk = -1;  // cached "findMe" preference
void setFindMe(bool on) {
  Preferences p;
  p.begin("net", false);
  p.putBool("findMe", on);
  if (!on) p.remove("fresh");
  p.end();
  findOk = on;
}
bool findMeAllowed() {
  if (findOk < 0) {
    Preferences p;
    p.begin("net", true);
    findOk = p.getBool("findMe", true);
    p.end();
  }
  return findOk;
}

bool takeFreshSetup() {
  Preferences p;
  p.begin("net", false);
  bool f = p.getBool("fresh", false);
  if (f) p.remove("fresh");
  p.end();
  return f;
}

void startSetupPortal() {
  if (portal) return;
  portal = true;
  // The radio has one Wi-Fi radio: when it joins the home network, the setup network has to move
  // to that network's channel, which drops the phone. So start it on the channel of the strongest
  // network around (usually the home router), and most of the time nothing has to move.
  WiFi.mode(WIFI_STA);
  int n = WiFi.scanNetworks(false, false);
  int ch = 1, best = -1000;
  for (int i = 0; i < n; i++)
    if (WiFi.RSSI(i) > best) best = WiFi.RSSI(i), ch = WiFi.channel(i);
  if (hasWifi())  // a saved network wins (its channel is the one that matters)
    for (int i = 0; i < n; i++)
      if (WiFi.SSID(i) == s_ssid) { ch = WiFi.channel(i); break; }
  WiFi.scanDelete();
  // AP+STA: keep trying the saved network in the background, and allow a WiFi scan.
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("Shantyman-Setup", nullptr, ch);
  // Phones show the setup page by themselves only if the network points them at the radio: its
  // DHCP names the radio as the DNS server (which answers every name with the radio, below), and
  // hands out the page's address too (DHCP option 114, which newer phones open directly).
  const IPAddress ap(192, 168, 4, 1);
  if (!WiFi.softAPConfig(ap, ap, IPAddress(255, 255, 255, 0), IPAddress(192, 168, 4, 2), ap))
    log_e("Setup network: couldn't name the radio as its DNS server");
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 2)
  if (!WiFi.AP.enableDhcpCaptivePortal()) log_w("Setup network: no captive-portal address in DHCP");
#endif
  if (hasWifi()) WiFi.begin(s_ssid.c_str(), s_pass.c_str());
  WiFi.scanNetworks(true);  // async; results served at /api/scan
  dns.start(53, "*", WiFi.softAPIP());  // every name resolves to us -> phone shows the page
  log_w("Setup network 'Shantyman-Setup' at %s, channel %d", WiFi.softAPIP().toString().c_str(), ch);
}

void stopSetupPortal() {
  if (!portal) return;
  portal = false;
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  log_i("Home network back; setup network closed");
}

bool inSetupPortal() { return portal; }

static volatile bool held = false;
void holdPortal(bool h) { held = h; }
bool portalHeld() { return held; }
void joinFromSetup() {
  held = true;
  WiFi.disconnect(false);
  WiFi.begin(s_ssid.c_str(), s_pass.c_str());  // AP stays up (AP+STA)
}

void loopSetupPortal() {
  if (portal) dns.processNextRequest();
}

// mDNS settles name clashes by itself (a second "shantyman-den" becomes "shantyman-den-2"), so read back what it uses.
String liveHostName() {
  char buf[64] = {};
  if (mdns_hostname_get(buf) == ESP_OK && buf[0]) return String(buf);
  return hostName();
}
void startMdns() {
  MDNS.end();
  MDNS.begin(hostName().c_str());
  MDNS.addService("https", "tcp", 443);  // the only port the radio opens
  WiFi.setHostname(hostName().c_str());
}

}  // namespace netcfg
