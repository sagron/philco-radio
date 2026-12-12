#include "netconfig.h"
#include "logbuf.h"
#include "netlink.h"

#include "config.h"

#include <AsyncUDP.h>
#include <Preferences.h>
#include <WiFi.h>

#include <algorithm>
#include <mutex>
#include <vector>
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

// The setup network's name server: every name a phone looks up is the radio, so its "is there
// internet?" check (Android: connectivitycheck.gstatic.com) reaches the radio and is sent to the
// setup page, which the phone then pops up, like a hotel's Wi-Fi sign-in. Each lookup is logged.
// A query is read only within its length: anything malformed is dropped.
static AsyncUDP dnsUdp;
static void answerLookup(AsyncUDPPacket& p) {
  const uint8_t* q = p.data();
  const size_t n = p.length();
  if (p.localIP() != WiFi.softAPIP()) return;  // only phones on the setup network, never the home network
  if (!q || n < 17 || n > 512 || (q[2] & 0x80)) return;  // header + 1-byte name + type + class; a query, not a reply
  if (((q[4] << 8) | q[5]) != 1 || ((q[2] >> 3) & 0x0f) != 0) return;  // one question, a standard query
  char name[96];
  size_t i = 12, len = 0;
  while (q[i]) {  // labels: a length byte, then that many characters
    uint8_t l = q[i];
    if ((l & 0xc0) || i + 1 + l >= n) return;  // no compression in a question; stays inside the packet
    for (uint8_t k = 0; k < l && len + 2 < sizeof name; k++) {
      char c = (char)q[i + 1 + k];
      name[len++] = (c > 0x20 && c < 0x7f) ? c : '?';
    }
    i += 1 + l;
    if (q[i] && len + 2 < sizeof name) name[len++] = '.';
  }
  name[len] = 0;
  if (i + 5 > n) return;  // the name's end, then type and class
  const uint16_t type = (q[i + 1] << 8) | q[i + 2];
  const size_t qEnd = i + 5;
  uint8_t out[512 + 16];
  memcpy(out, q, qEnd);           // the header and the question, as asked
  out[2] = 0x84 | (q[2] & 0x01);  // a reply, authoritative, recursion as asked
  out[3] = 0x80;                  // recursion available, no error
  out[6] = 0, out[7] = type == 1 || type == 255;  // an address answer for A (and ANY); others get none
  out[8] = out[9] = out[10] = out[11] = 0;
  size_t m = qEnd;
  if (out[7]) {
    const IPAddress ip = WiFi.softAPIP();
    const uint8_t a[16] = {0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 10, 0, 4,  // the name above, A, IN, 10 s, 4 bytes
                           ip[0], ip[1], ip[2], ip[3]};
    memcpy(out + m, a, sizeof a);
    m += sizeof a;
  }
  p.write(out, m);  // back to the phone, on the network it asked on
  log_i("Setup network: looked up %s (type %u)", name, (unsigned)type);
}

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
  String ssid = p.getString("ssid", isPlaceholder(WIFI_SSID) ? "" : WIFI_SSID);
  String pass = p.getString("pass", isPlaceholder(WIFI_SSID) ? "" : WIFI_PASSWORD);
  String wiim = p.getString("wiim", isPlaceholder(WIIM_HOST) ? "" : WIIM_HOST);
  String wiimId = p.getString("wiimId", "");
  String subnets = p.getString("subnets", "");
  String host = p.getString("host", "");  // set by hand in the app; "" = follow the radio's name
  String ui = p.getString("ui", UI_PASSWORD);
  p.end();
  std::lock_guard<std::mutex> l(mu);  // the web server saves new settings while other tasks read them
  s_ssid = ssid;
  s_pass = pass;
  s_wiim = wiim;
  s_wiimId = wiimId;
  s_subnets = subnets;
  s_host = host;
  s_ui = ui;
}

String ssid() {
  std::lock_guard<std::mutex> l(mu);
  return s_ssid;
}
String password() {
  std::lock_guard<std::mutex> l(mu);
  return s_pass;
}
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
String uiPassword() {
  std::lock_guard<std::mutex> l(mu);
  return s_ui;
}
bool hasWifi() {
  std::lock_guard<std::mutex> l(mu);
  return !s_ssid.isEmpty();
}

bool save(const String& ssid, const String& pass, const String& wiim, const String& uiPass) {
  if (ssid.isEmpty()) return false;
  Preferences p;
  p.begin("net", false);
  p.putString("ssid", ssid);
  p.putString("pass", pass);
  if (!wiim.isEmpty()) p.putString("wiim", wiim);
  if (!uiPass.isEmpty()) p.putString("ui", uiPass);
  p.putBool("fresh", true);  // (read once at start; earlier firmware listed the radio for an hour after setup)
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
String deviceName() {
  String n = hostName();
  if (n.length()) n.setCharAt(0, toupper((unsigned char)n[0]));
  return n;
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

void saveWifi(const String& ssid, const String& pass) {
  if (ssid.isEmpty()) return;
  Preferences p;
  if (!p.begin("net", false)) return;
  p.putString("ssid", ssid);
  p.putString("pass", pass);
  p.end();
  load();
}

void clearWifi() {
  Preferences p;
  p.begin("net", false);
  p.remove("ssid");
  p.remove("pass");
  p.end();
  std::lock_guard<std::mutex> l(mu);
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

// ---- The setup page's network list. Scans run on the main loop only; the web server reads the
// list under the lock. Each entry is one network name on one channel.
static const char* AP_NAME = "Shantyman-Setup";
static const uint32_t STEP_MS = 3000;  // between one-channel scans
struct Seen {
  String ssid;
  uint8_t ch;
  int8_t rssi;
  bool lock;
};
static std::vector<Seen> seen;  // under mu
static volatile bool fullWanted = false;
static bool fullRunning = false, stepRunning = false;
static uint8_t stepCh = 0, otherCh = 0;
static uint32_t nextStep = 0, turn = 0;

// Takes the finished scan's results: all of them (ch -1: a full scan, the list starts again) or
// one channel's (its networks updated, new ones added; nothing removed, so the page never jumps).
static void keepScan(int ch) {
  int n = WiFi.scanComplete();
  std::vector<Seen> got;
  for (int i = 0; i < n && got.size() < 64; i++) {
    String s = WiFi.SSID(i);
    if (s.isEmpty() || s == AP_NAME) continue;  // hidden, or a setup network (this radio's or another's)
    uint8_t c = WiFi.channel(i);
    int8_t rssi = WiFi.RSSI(i);
    bool lock = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    auto it = std::find_if(got.begin(), got.end(), [&](const Seen& x) { return x.ssid == s && x.ch == c; });
    if (it == got.end()) got.push_back({s, c, rssi, lock});
    else if (rssi > it->rssi) it->rssi = rssi, it->lock = lock;  // two access points, one name
  }
  std::lock_guard<std::mutex> l(mu);
  if (ch < 0) {
    seen = got;
    return;
  }
  for (auto& g : got) {
    auto it = std::find_if(seen.begin(), seen.end(), [&](const Seen& x) { return x.ssid == g.ssid && x.ch == g.ch; });
    if (it != seen.end()) *it = g;
    else if (seen.size() < 64) seen.push_back(g);
  }
}

void startSetupPortal() {
  if (portal) return;
  portal = true;
  // The radio has one Wi-Fi radio: when it joins the home network, the setup network has to move
  // to that network's channel, which drops the phone. So start it on the channel of the strongest
  // network around (usually the home router), and most of the time nothing has to move.
  WiFi.setHostname(deviceName().c_str());  // before mode(): see startNetwork() in main.cpp
  WiFi.mode(WIFI_STA);
  netlink::prepareWifi();
  int n = WiFi.scanNetworks(false, false);
  int ch = 1, best = -1000;
  for (int i = 0; i < n; i++)
    if (WiFi.RSSI(i) > best) best = WiFi.RSSI(i), ch = WiFi.channel(i);
  String saved = ssid();
  if (!saved.isEmpty())  // a saved network wins (its channel is the one that matters)
    for (int i = 0; i < n; i++)
      if (WiFi.SSID(i) == saved) { ch = WiFi.channel(i); break; }
  keepScan(-1);  // the setup page's list starts from this scan
  WiFi.scanDelete();
  // AP+STA: keep trying the saved network in the background, and allow a WiFi scan.
  WiFi.setHostname(deviceName().c_str());  // before mode(): see startNetwork() in main.cpp
  WiFi.mode(WIFI_AP_STA);
  netlink::prepareWifi();
  WiFi.softAP(AP_NAME, nullptr, ch);
  // Phones show the setup page by themselves only if the network points them at the radio: its
  // DHCP names the radio as the DNS server, which answers every name with the radio (below), so a
  // phone's "is there internet?" check lands on the radio and is sent to the setup page.
  // Not a private address (192.168.x.x): Android won't show a sign-in page when its check's name
  // comes back private, it just says "no internet". 4.3.2.1 is only ever seen on this network.
  const IPAddress ap(4, 3, 2, 1);
  if (!WiFi.softAPConfig(ap, ap, IPAddress(255, 255, 255, 0), IPAddress(4, 3, 2, 2), ap))
    log_e("Setup network: couldn't name the radio as its DNS server");
  static bool watching = false;  // what phones do on the setup network, in the log
  if (!watching) {
    watching = true;
    Network.onEvent([](arduino_event_id_t e, arduino_event_info_t info) {
      if (e == ARDUINO_EVENT_WIFI_AP_STACONNECTED) log_event("Setup network: a phone joined");
      else if (e == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) log_event("Setup network: a phone left");
      else if (e == ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED)
        log_event("Setup network: gave a phone %s", IPAddress(info.wifi_ap_staipassigned.ip.addr).toString().c_str());
    });
  }
  if (!saved.isEmpty()) WiFi.begin(saved.c_str(), password().c_str());
  nextStep = millis() + STEP_MS;
  dnsUdp.onPacket(answerLookup);  // every name is the radio -> the phone shows the page
  if (!dnsUdp.listen(53)) log_e("Setup network: the name server didn't start");
  log_w("Setup network 'Shantyman-Setup' at %s, channel %d", WiFi.softAPIP().toString().c_str(), ch);
}

void stopSetupPortal() {
  if (!portal) return;
  portal = false;
  dnsUdp.close();
  WiFi.softAPdisconnect(true);
  WiFi.setHostname(deviceName().c_str());  // before mode(): see startNetwork() in main.cpp
  WiFi.mode(WIFI_STA);
  netlink::prepareWifi();
  log_event("Home network back; setup network closed");
}

bool inSetupPortal() { return portal; }

static volatile bool held = false;
void holdPortal(bool h) { held = h; }
bool portalHeld() { return held; }
void joinFromSetup() {
  held = true;
  WiFi.disconnect(false);
  String s = ssid(), pw = password();
  WiFi.begin(s.c_str(), pw.c_str());  // AP stays up (AP+STA)
}

void loopSetupPortal() {
  // (The name server answers by itself: AsyncUDP.)
  if (!portal) return;
  int16_t r = WiFi.scanComplete();
  if (r == WIFI_SCAN_RUNNING) return;
  if (r >= 0) keepScan(fullRunning ? -1 : stepCh);
  if (r >= 0 || fullRunning || stepRunning) {  // finished (or failed): the next one waits its turn
    WiFi.scanDelete();
    fullRunning = stepRunning = false;
    nextStep = millis() + STEP_MS;
  }
  if (held) return;  // joining the home network: the radio is busy with that
  if (fullWanted) {
    fullWanted = false;
    fullRunning = WiFi.scanNetworks(true, false, false, 120) == WIFI_SCAN_RUNNING;
    return;
  }
  if ((int32_t)(millis() - nextStep) < 0) return;
  // One channel at a time, about a tenth of a second each, a few seconds apart: phones on the
  // setup network don't notice. Every other turn is the setup network's own channel (no tuning
  // away at all); the turns between work through the rest, so each network updates every ~40 s.
  uint8_t home = WiFi.channel();
  if (++turn % 2) stepCh = home;
  else {
    do otherCh = otherCh % 13 + 1;
    while (otherCh == home);
    stepCh = otherCh;
  }
  stepRunning = WiFi.scanNetworks(true, false, false, 100, stepCh) == WIFI_SCAN_RUNNING;
  if (!stepRunning) nextStep = millis() + STEP_MS;
}

std::vector<SeenNet> seenNetworks(bool& scanning) {
  std::vector<SeenNet> out;
  {
    std::lock_guard<std::mutex> l(mu);
    scanning = fullWanted || fullRunning;
    for (auto& s : seen) {
      auto it = std::find_if(out.begin(), out.end(), [&](const SeenNet& x) { return x.ssid == s.ssid; });
      if (it == out.end()) out.push_back({s.ssid, s.rssi, s.lock});
      else if (s.rssi > it->rssi) it->rssi = s.rssi, it->lock = s.lock;  // the same name on another channel
    }
  }
  std::sort(out.begin(), out.end(), [](const SeenNet& a, const SeenNet& b) { return a.rssi > b.rssi; });
  if (out.size() > 40) out.resize(40);
  return out;
}

void lookAgain() {
  std::lock_guard<std::mutex> l(mu);
  seen.clear();
  fullWanted = true;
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
  // A new name (from Settings) on the Wi-Fi link that's already running: the router gets it the next
  // time the radio renews its address or reconnects. (WiFi.setHostname only sets the name the link
  // starts with.)
  WiFi.setHostname(deviceName().c_str());
  if (WiFi.STA.started()) WiFi.STA.setHostname(deviceName().c_str());
}

}  // namespace netcfg
