#include "netlink.h"

#include <ETH.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <lwip/inet.h>
#include <ping/ping_sock.h>

#include <algorithm>
#include <atomic>
#include <vector>
#include <utility>

#include "logbuf.h"
#include "net_task.h"
#include "netconfig.h"

// Waveshare ESP32-P4-WIFI6-DEV-KIT: IP101GR PHY on the P4's own Ethernet (RMII), PHY address 1,
// management on MDC 31 / MDIO 52, reset on GPIO 51, 50 MHz reference clock from the PHY into GPIO 50.
// The RMII data pins (28-30, 34, 35, 49) are the P4's fixed defaults for this layout. VERIFY on the
// bench: plug in a cable and look for "ethernet: up" in the log.
namespace {
constexpr int ETH_ADDR = 1, ETH_MDC = 31, ETH_MDIO = 52, ETH_RESET = 51;

volatile bool ethIp = false;    // Ethernet has an address
volatile bool changed = false;  // something happened on Ethernet: sort out Wi-Fi in loop()
bool started = false, deferred = false;
constexpr uint32_t BOOT_WINDOW_MS = 131000;  // just past main.cpp's recovery window (130 s)

// The home network's access points: each one's address, channel and last signal, kept across restarts.
// When a search misses the network (seen hearing only one or two networks of the dozen around, and
// none of ours), the radio aims at the strongest of these by address and channel instead of only the
// last one it used, and tries the next one if that fails. A network that hides its name sends
// beacons with a blank one, so a search also recognises it by these addresses.
struct KnownAp {
  uint8_t b[6];
  uint8_t ch;
  int8_t rssi;
};
constexpr int MAX_APS = 6;
KnownAp aps[MAX_APS];
int apsN = -1;  // not read yet
void loadAps() {
  if (apsN >= 0) return;
  apsN = 0;
  Preferences p;
  if (!p.begin("net", true)) return;
  size_t n = p.getBytesLength("aps");
  if (n && n % sizeof(KnownAp) == 0 && n <= sizeof aps) {
    p.getBytes("aps", aps, n);
    apsN = n / sizeof(KnownAp);
  } else if (p.getBytes("apB", aps[0].b, 6) == 6 && (aps[0].ch = p.getUChar("apC", 0))) {
    aps[0].rssi = -90;  // the one access point earlier firmware kept
    apsN = 1;
  }
  p.end();
}
// Notes one of our access points as heard or joined. Saved when it's new or has changed channel (not
// for every new signal reading: flash wears).
void noteAp(const uint8_t* b, int ch, int rssi) {
  loadAps();
  if (!b || ch <= 0 || ch > 14) return;
  int i = 0;
  while (i < apsN && memcmp(aps[i].b, b, 6)) i++;
  bool save = true;
  if (i < apsN) {
    if (aps[i].ch == ch) save = false;
    else
      log_event("wifi: access point %02X:%02X:%02X:%02X:%02X:%02X moved from channel %d to %d", b[0], b[1], b[2], b[3], b[4], b[5], aps[i].ch, ch);
  } else if (apsN < MAX_APS) {
    i = apsN++;
  } else {  // full: the weakest goes
    i = 0;
    for (int j = 1; j < apsN; j++)
      if (aps[j].rssi < aps[i].rssi) i = j;
  }
  memcpy(aps[i].b, b, 6);
  aps[i].ch = ch;
  aps[i].rssi = rssi < -127 ? -127 : rssi > 0 ? 0 : rssi;
  if (!save) return;
  Preferences p;
  if (p.begin("net", false)) {
    p.putBytes("aps", aps, apsN * sizeof(KnownAp));
    p.end();
  }
}
// The access point that last dropped or refused the radio, and when: for 15 minutes another one
// that's heard is joined in its place (one access point's 2.4 GHz radio was seen going off the air for minutes
// at a time, again and again, while the other stayed up).
uint8_t droppedBy[6];
uint32_t droppedAt = 0;
bool recentlyDropped(const uint8_t* b) { return droppedAt && b && millis() - droppedAt < 15 * 60000 && !memcmp(droppedBy, b, 6); }
// Every disconnect, and why (for saying why a network chosen in the app didn't take the radio).
std::atomic<uint32_t> discN{0};
std::atomic<uint8_t> discWhy{0};
// Moving to another network from the app (switchNetwork() below). While it's trying, the radio's own
// reconnecting, roaming and router check stay out of the way.
enum class Sw : uint8_t { Idle, Trying, Joined, Failed };
Sw sw = Sw::Idle;
bool netsRunning = false;  // the app's network list is being searched for
// Any access point that drops or refuses the radio goes on that list, with the address Wi-Fi gives
// with the disconnect: after "lock to access point" in UniFi, the other access points refuse it
// (AUTH_FAIL), and the strongest one heard was always one of those.
void onWifiEvent(arduino_event_id_t e, arduino_event_info_t info) {
  if (e != ARDUINO_EVENT_WIFI_STA_DISCONNECTED) return;
  const auto& d = info.wifi_sta_disconnected;
  discWhy = d.reason;
  discN++;
  static const uint8_t none[6] = {};
  // Not our own leaving (8), and not "no access point found" / "leaving" (no access point to name).
  if (d.reason == 8 || d.reason == 36 || d.reason == 201 || !memcmp(d.bssid, none, 6)) return;
  memcpy(droppedBy, d.bssid, 6);
  droppedAt = millis() ? millis() : 1;
}
bool isKnownAp(const uint8_t* b) {
  loadAps();
  for (int i = 0; i < apsN; i++)
    if (b && !memcmp(aps[i].b, b, 6)) return true;
  return false;
}
// The signal while joined, read every 5 s (each reading asks the Wi-Fi chip over its link).
int sampledRssi = 0;

void onEvent(arduino_event_id_t e) {
  switch (e) {
    case ARDUINO_EVENT_ETH_START:
      ETH.setHostname(netcfg::deviceName().c_str());
      break;
    case ARDUINO_EVENT_ETH_GOT_IP:
      ethIp = true;
      changed = true;
      break;
    case ARDUINO_EVENT_ETH_LOST_IP:
    case ARDUINO_EVENT_ETH_DISCONNECTED:
    case ARDUINO_EVENT_ETH_STOP:
      ethIp = false;
      changed = true;
      break;
    default:
      break;
  }
}
}  // namespace

namespace netlink {

static void startPort() {
  if (started) return;
  Network.onEvent(onEvent);
  started = ETH.begin(ETH_PHY_IP101, ETH_ADDR, ETH_MDC, ETH_MDIO, ETH_RESET, EMAC_CLK_EXT_IN);
  if (!started) log_w("ethernet: the port didn't start (Wi-Fi only)");
}

void begin(bool now) {
  if (now) startPort();
  else deferred = true;
}

bool portOn() { return started; }

// Wi-Fi 6: read once, then kept here. Off unless turned on in the app: the radio's drops so far came
// on a link that had agreed Wi-Fi 6, and two hours as Wi-Fi 4 were clean.
static int8_t ax = -1;
static bool rejoin = false;  // the setting changed: join again in loop() (not from the web task)
static const char* mode = "";
bool wifi6() {
  if (ax < 0) {
    Preferences p;
    ax = p.begin("net", true) && p.getBool("ax", false);
    p.end();
  }
  return ax;
}
void setWifi6(bool on) {
  if (on == wifi6()) return;
  Preferences p;
  if (p.begin("net", false)) {
    p.putBool("ax", on);
    p.end();
  }
  ax = on;
  log_event("wifi: Wi-Fi 6 %s; joining again", on ? "on" : "off");
  rejoin = true;
}
const char* linkMode() { return !wired() && WiFi.status() == WL_CONNECTED ? mode : ""; }

// Preferred access point, chosen in the app. For a radio where two access points' coverage overlaps
// (both heard at about the same strength), so it stays on one instead of moving between them. Unlike
// UniFi's "lock to access point" (after which the other access points refused the radio outright),
// the others still take it while the preferred one is gone.
static uint8_t pref[6];
static int8_t prefOn = -1;     // not read yet
static bool prefLook = false;  // the preference changed: look for it now
static bool hasPref() {
  if (prefOn < 0) {
    Preferences p;
    prefOn = p.begin("net", true) && p.getBytes("apPref", pref, 6) == 6;
    p.end();
  }
  return prefOn;
}
static bool isPref(const uint8_t* b) { return b && hasPref() && !memcmp(b, pref, 6); }
static String apId(const uint8_t* b) {
  char s[18];
  snprintf(s, sizeof s, "%02X:%02X:%02X:%02X:%02X:%02X", b[0], b[1], b[2], b[3], b[4], b[5]);
  return s;
}
bool setPreferredAp(const char* id) {
  uint8_t b[6];
  bool none = !id || !*id;
  if (!none && sscanf(id, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) return false;
  Preferences p;
  if (!p.begin("net", false)) return false;
  if (none) p.remove("apPref");
  else p.putBytes("apPref", b, 6);
  p.end();
  prefOn = !none;
  if (!none) memcpy(pref, b, 6);
  log_event("wifi: preferred access point %s", none ? "none (the strongest)" : id);
  prefLook = !none;
  return true;
}

void prepareWifi() {
  uint8_t protocols = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | (wifi6() ? WIFI_PROTOCOL_11AX : 0);
  if (esp_err_t e = esp_wifi_set_protocol(WIFI_IF_STA, protocols); e != ESP_OK)
    log_w("wifi: couldn't set Wi-Fi 6 %s (%d)", wifi6() ? "on" : "off", e);
  // The framework's default is a fast search that joins the first access point of the network it
  // hears, however weak; this network has several (channels 1, 6 and 11), so the radio's own
  // reconnecting often landed on a distant one. Every channel is heard, then the strongest joined.
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  // 20 MHz channels: 40 MHz on 2.4 GHz overlaps its neighbours and loses more to interference, and the
  // radio never needs the extra speed (a few hundred kbit/s at most).
  if (esp_err_t e = esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20); e != ESP_OK)
    log_w("wifi: couldn't keep to 20 MHz channels (%d)", e);
}

// The framework's own reconnecting gives up after some failures (a timeout, an access point it
// couldn't find): with a network of several access points that happens now and then, and the
// radio stayed off the network until restarted. So: off Wi-Fi for 3 s, then every 30 s, try again (not while a
// cable is in, or while the setup page is joining a network).
static void keepTrying() {
  static uint32_t since = 0;
  static bool dropped = false;  // was on Wi-Fi: a drop, not a start that's still joining
  static bool everUp = false;
  static int fallback = 0;      // which remembered access point to aim at next, strongest first
  if (sw == Sw::Trying || netsRunning) {
    since = 0;
    return;
  }
  if (wired() ||WiFi.status() == WL_CONNECTED || !netcfg::hasWifi() || netcfg::portalHeld()) {
    dropped = WiFi.status() == WL_CONNECTED;
    if (dropped) {
      everUp = true;
      fallback = 0;
    }
    since = 0;
    return;
  }
  // After a drop the first try comes at 3 s: the Wi-Fi chip's own reconnecting kept saying "no
  // access point" for half a minute while our own search found one at once (two access points of
  // about the same strength, the radio moving between them). At start-up, 8 s (it was 30: the
  // chip's own join can miss for that long). Then every 30 s.
  static bool tried = false;
  uint32_t now = millis();
  if (!since) {
    since = now ? now : 1;
    tried = false;
  }
  uint32_t wait = tried ? 30000u : dropped ? 3000u : everUp ? 30000u : 8000u;
  if (now - since < wait) return;
  since = now ? now : 1;
  tried = true;
  // The Wi-Fi chip's own reconnecting stays out of the way while we search: its attempts cut the
  // search short (one or two networks heard where a quiet search hears a dozen).
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false);  // the setup network, if open, stays
  delay(200);              // a join in progress lets go of the radio first
  String want = netcfg::ssid();
  // Look for it ourselves (about 1.5 s; only while off Wi-Fi), and once more if the first search
  // misses it: the log then says whether the network was heard at all, where and how strong, and we
  // go straight to the strongest access point on its channel.
  int n = -1, best = -1, seen = 0;
  for (int pass = 0; pass < 2 && best < 0; pass++) {
    if (pass) {
      WiFi.scanDelete();
      delay(100);
    }
    n = WiFi.scanNetworks(false, true, false, 120);  // hidden ones too
    seen = 0;
    for (int i = 0; i < n; i++) {
      if (WiFi.SSID(i) != want && !(WiFi.SSID(i).isEmpty() && isKnownAp(WiFi.BSSID(i)))) continue;
      seen++;
      noteAp(WiFi.BSSID(i), WiFi.channel(i), WiFi.RSSI(i));
      // Strongest, but not the one that just dropped us if there's another.
      // The preferred access point, if one is set, before a stronger one.
      bool iBad = recentlyDropped(WiFi.BSSID(i)), bestBad = best >= 0 && recentlyDropped(WiFi.BSSID(best));
      bool iPref = isPref(WiFi.BSSID(i)), bestPref = best >= 0 && isPref(WiFi.BSSID(best));
      if (best < 0 || (bestBad && !iBad) || (iBad == bestBad && (iPref != bestPref ? iPref : WiFi.RSSI(i) > WiFi.RSSI(best)))) best = i;
    }
  }
  if (best >= 0) {
    uint8_t bssid[6];
    memcpy(bssid, WiFi.BSSID(best), 6);
    int ch = WiFi.channel(best), rssi = WiFi.RSSI(best);
    log_w("wifi: not connected; '%s' heard from %d access point(s), best %s on channel %d at %d dBm%s: joining it", want.c_str(), seen,
          WiFi.BSSIDstr(best).c_str(), ch, rssi, WiFi.SSID(best).isEmpty() ? " (name hidden)" : "");
    WiFi.scanDelete();
    WiFi.begin(want.c_str(), netcfg::password().c_str(), ch, bssid);
    WiFi.setAutoReconnect(true);
    return;
  }
  for (int i = 0; i < n && i < 8; i++)
    log_w("wifi:   heard '%s' (%s) on channel %d at %d dBm", WiFi.SSID(i).c_str(), WiFi.BSSIDstr(i).c_str(), WiFi.channel(i), WiFi.RSSI(i));
  WiFi.scanDelete();
  // Not heard: aim at the remembered access points by address and channel, strongest (as last heard)
  // first, the next one on the next try. A join aimed at one access point doesn't need the search to
  // have heard it.
  loadAps();
  if (apsN > 0) {
    int order[MAX_APS];
    for (int i = 0; i < apsN; i++) order[i] = i;
    for (int i = 1; i < apsN; i++)
      for (int j = i; j > 0 && (isPref(aps[order[j]].b) || (!isPref(aps[order[j - 1]].b) && aps[order[j]].rssi > aps[order[j - 1]].rssi)); j--)
        std::swap(order[j], order[j - 1]);
    const KnownAp& a = aps[order[fallback++ % apsN]];
    log_w("wifi: not connected; '%s' not heard (%d other networks were): trying %02X:%02X:%02X:%02X:%02X:%02X on channel %d (%d dBm when last heard)",
          want.c_str(), n < 0 ? 0 : n, a.b[0], a.b[1], a.b[2], a.b[3], a.b[4], a.b[5], a.ch, a.rssi);
    WiFi.begin(want.c_str(), netcfg::password().c_str(), a.ch, a.b);
    WiFi.setAutoReconnect(true);
    return;
  }
  log_w("wifi: not connected; '%s' not heard (%d other networks were): trying again", want.c_str(), n < 0 ? 0 : n);
  WiFi.begin(want.c_str(), netcfg::password().c_str());
  WiFi.setAutoReconnect(true);
}

// Joined, but nothing gets through: the radio and the access point disagree about the connection
// (seen after an access point restarts or changes channel), and the framework still says
// "connected", so nothing above would ever try again. Every 30 s, ping the router; when it hasn't
// answered three times running and the Internet check is failing too (a router that ignores pings
// but passes traffic is left alone), join again.
namespace {
esp_ping_handle_t pingH = nullptr;
std::atomic<int> pingReplies{0};
std::atomic<bool> pingEnded{false};
void onPingReply(esp_ping_handle_t, void*) { pingReplies++; }
void onPingEnd(esp_ping_handle_t, void*) { pingEnded = true; }
}  // namespace
static void checkRouter() {
  static uint32_t last = 0;
  static int misses = 0;
  if (wired() || WiFi.status() != WL_CONNECTED || sw == Sw::Trying) {
    misses = 0;
    last = millis();  // a new connection gets its first 30 s in peace
    if (pingH && pingEnded) {
      esp_ping_delete_session(pingH);
      pingH = nullptr;
    }
    return;
  }
  if (pingH) {
    if (!pingEnded) return;
    esp_ping_delete_session(pingH);
    pingH = nullptr;
    misses = pingReplies ? 0 : misses + 1;
    if (misses >= 3 && !net::internetOk()) {
      log_w("wifi: joined, but not even the router (%s) answers: joining again", WiFi.gatewayIP().toString().c_str());
      misses = 0;
      WiFi.disconnect(false);
      WiFi.begin(netcfg::ssid().c_str(), netcfg::password().c_str());
    }
    return;
  }
  if (millis() - last < 30000) return;
  last = millis();
  IPAddress gw = WiFi.gatewayIP();
  if ((uint32_t)gw == 0) return;
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  cfg.target_addr.type = IPADDR_TYPE_V4;
  cfg.target_addr.u_addr.ip4.addr = (uint32_t)gw;
  cfg.count = 3;
  cfg.interval_ms = 300;
  cfg.timeout_ms = 1000;
  cfg.task_stack_size = 3072;
  esp_ping_callbacks_t cb = {};
  cb.on_ping_success = onPingReply;
  cb.on_ping_end = onPingEnd;
  pingReplies = 0;
  pingEnded = false;
  if (esp_ping_new_session(&cfg, &cb, &pingH) != ESP_OK) {
    pingH = nullptr;
    return;
  }
  esp_ping_start(pingH);
}

// The radio is on mains power: Wi-Fi power saving only costs. With it on (the framework's default)
// the Wi-Fi chip dozes between beacons and the access point holds packets for it, so replies to
// the radio's own requests (the WiiM, station lookups) arrive late and those requests time out.
// Set on each connection, since a reconnect can bring the default back.
// What the link was like: on joining, every 5 minutes, and the last reading before it dropped, so
// the log says whether a drop came after the signal faded or with a good signal (the access point
// went away, changed channel or restarted).
static void linkLog() {
  static bool was = false;
  static int lastRssi = 0, lastCh = 0;
  static uint8_t ap[6];
  static uint32_t lastSample = 0, lastLog = 0, since = 0;
  bool on = !wired() && WiFi.status() == WL_CONNECTED;
  uint32_t now = millis();
  if (on && !was) {
    lastRssi = sampledRssi = WiFi.RSSI();
    lastCh = WiFi.channel();
    since = lastSample = lastLog = now;
    noteAp(WiFi.BSSID(), lastCh, lastRssi);
    if (const uint8_t* b = WiFi.BSSID()) memcpy(ap, b, 6);
    log_event("wifi: joined '%s' via %s on channel %d at %d dBm", WiFi.SSID().c_str(), WiFi.BSSIDstr().c_str(), lastCh, lastRssi);
  } else if (on) {
    if (now - lastSample >= 5000) {
      lastSample = now;
      int r = WiFi.RSSI();
      if (r) lastRssi = sampledRssi = r;
      lastCh = WiFi.channel();
    }
    // Stayed a minute: this is the access point to try first when a search doesn't hear the network.
    static bool kept = false;
    if (now - since < 60000) kept = false;
    else if (!kept) {
      kept = true;
      Preferences p;
      uint8_t old[6] = {};
      if (p.begin("net", false)) {
        p.getBytes("apB", old, 6);
        if (memcmp(old, ap, 6) || p.getUChar("apC", 0) != lastCh) {
          p.putBytes("apB", ap, 6);
          p.putUChar("apC", lastCh);
        }
        p.end();
      }
    }
    if (now - lastLog >= 300000) {
      lastLog = now;
      log_i("wifi: channel %d at %d dBm", lastCh, lastRssi);
    }
  } else if (was && !wired()) {
    memcpy(droppedBy, ap, 6);
    droppedAt = now ? now : 1;
    log_event("wifi: dropped after %u s; last reading channel %d at %d dBm", (unsigned)((now - since) / 1000), lastCh, lastRssi);
  }
  was = on;
}

// Joined but weak: once the signal has stayed under -70 dBm for a minute, look (in the background,
// at most every 2 minutes) for a stronger access point of the same network, and move to it when it's
// at least 8 dB better. Until now the radio only picked the strongest one after it had dropped.
// The search shares the one Wi-Fi radio: it steps off our channel for a moment per channel and comes
// back in between, and the access point holds our packets meanwhile, so it costs short pauses, not
// the connection. That's why it only runs when the signal is already poor.
static void roam() {
  constexpr int WEAK_DBM = -70, BETTER_BY_DB = 8, PREF_USABLE_DBM = -80;
  constexpr uint32_t WEAK_FOR_MS = 60000, EVERY_MS = 120000;
  constexpr uint32_t BACK_EVERY_MS = 300000;  // away from the preferred access point: look for it this often
  constexpr uint32_t LISTEN_MS = 60;  // per channel (the default is 120)
  static uint32_t weakSince = 0, lastLook = 0;
  static bool looking = false;
  uint32_t now = millis();
  if (wired() || WiFi.status() != WL_CONNECTED || netcfg::portalHeld() || sw == Sw::Trying) {
    weakSince = 0;
    if (looking && WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
      WiFi.scanDelete();
      looking = false;
    }
    return;
  }
  if (looking) {
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return;
    looking = false;
    String want = netcfg::ssid();
    const uint8_t* cur = WiFi.BSSID();
    int curRssi = sampledRssi, best = -1, prefAt = -1;
    for (int i = 0; i < n; i++) {
      const uint8_t* b = WiFi.BSSID(i);
      if (WiFi.SSID(i) != want && !(WiFi.SSID(i).isEmpty() && isKnownAp(b))) continue;
      noteAp(b, WiFi.channel(i), WiFi.RSSI(i));
      if (cur && !memcmp(b, cur, 6)) {
        curRssi = WiFi.RSSI(i);  // the same search's reading of where we are: a fair comparison
        continue;
      }
      if (isPref(b)) prefAt = i;
      if (recentlyDropped(b)) continue;
      if (best < 0 || WiFi.RSSI(i) > WiFi.RSSI(best)) best = i;
    }
    // Back to the preferred access point when it's heard and usable.
    if (prefAt >= 0 && WiFi.RSSI(prefAt) >= PREF_USABLE_DBM) {
      uint8_t bssid[6];
      memcpy(bssid, WiFi.BSSID(prefAt), 6);
      int ch = WiFi.channel(prefAt), rssi = WiFi.RSSI(prefAt);
      log_event("wifi: the preferred access point %s is heard (channel %d at %d dBm): moving to it", WiFi.BSSIDstr(prefAt).c_str(), ch, rssi);
      WiFi.scanDelete();
      WiFi.begin(want.c_str(), netcfg::password().c_str(), ch, bssid);
      return;
    }
    if (isPref(cur) || curRssi > WEAK_DBM) {  // on the preferred one, or only looking for it: stay
      if (n >= 0) WiFi.scanDelete();
      return;
    }
    if (best >= 0 && WiFi.RSSI(best) >= curRssi + BETTER_BY_DB) {
      uint8_t bssid[6];
      memcpy(bssid, WiFi.BSSID(best), 6);
      int ch = WiFi.channel(best), rssi = WiFi.RSSI(best);
      log_event("wifi: signal weak (%d dBm): moving to %s on channel %d at %d dBm", curRssi, WiFi.BSSIDstr(best).c_str(), ch, rssi);
      WiFi.scanDelete();
      WiFi.begin(want.c_str(), netcfg::password().c_str(), ch, bssid);
      return;
    }
    if (n >= 0) WiFi.scanDelete();
    log_i("wifi: signal weak (%d dBm), but no access point of '%s' is clearly stronger", curRssi, want.c_str());
    return;
  }
  if (netsRunning) return;  // the app's search has the Wi-Fi radio (and the results) for now
  bool away = hasPref() && !isPref(WiFi.BSSID());
  if (away && (prefLook || !lastLook || now - lastLook >= BACK_EVERY_MS)) {
    prefLook = false;
    lastLook = now ? now : 1;
    if (WiFi.scanNetworks(true, true, false, LISTEN_MS) == WIFI_SCAN_RUNNING) looking = true;
    return;
  }
  prefLook = false;
  // On the preferred access point the radio stays, weak or not (it's left only if it goes).
  if (!away && hasPref()) {
    weakSince = 0;
    return;
  }
  if (!sampledRssi || sampledRssi > WEAK_DBM) {
    weakSince = 0;
    return;
  }
  if (!weakSince) weakSince = now ? now : 1;
  if (now - weakSince < WEAK_FOR_MS || (lastLook && now - lastLook < EVERY_MS)) return;
  lastLook = now ? now : 1;
  if (WiFi.scanNetworks(true, true, false, LISTEN_MS) == WIFI_SCAN_RUNNING) looking = true;
}

// ---- Another network, chosen in the app. The radio tries it while the app waits and keeps it only if
// it joins; if not, it goes back to the network it was on and says why. So a mistyped password can't
// strand it (the setup network is still there for a radio that's on no network at all).
namespace {
struct Net {
  String ssid;
  int8_t rssi;
  bool lock;
};
std::vector<Net> nets;   // what the last search heard, strongest first
bool netsWanted = false;
uint32_t netsAt = 0;     // when that search finished
String swSsid, swPass, swOld, swOldPass, swError, swIp;
uint32_t swAt = 0, swTryAt = 0, swDisc = 0;
int swTries = 0;
std::atomic<uint32_t> seqN{0};
constexpr uint32_t SWITCH_MS = 30000;  // how long the new network gets
constexpr uint32_t NETS_KEPT_MS = 300000;
}  // namespace

uint32_t seq() { return seqN; }

void findNetworks() {
  netsWanted = true;
  if (sw != Sw::Trying) sw = Sw::Idle;  // the last attempt's outcome has been seen
  seqN++;
}

bool joinNetwork(const String& ssid, const String& pass) {
  if (ssid.isEmpty() || ssid.length() > 32 || pass.length() > 64 || (pass.length() && pass.length() < 8)) return false;
  if (sw == Sw::Trying || netcfg::portalHeld() || netcfg::inSetupPortal()) return false;
  swSsid = ssid;
  swPass = pass;
  swError = swIp = "";
  swAt = 0;
  sw = Sw::Trying;
  seqN++;
  return true;
}

static void forgetAps() {  // a different network: the old one's access points and preferred one go
  apsN = 0;
  prefOn = 0;
  droppedAt = 0;
  Preferences p;
  if (p.begin("net", false)) {
    p.remove("aps");
    p.remove("apB");
    p.remove("apC");
    p.remove("apPref");
    p.end();
  }
}

static const char* whyNot(uint8_t r) {
  switch (r) {
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
      return "The radio can't hear that network. It joins 2.4 GHz networks only: check the name, and that it's in range.";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_MIC_FAILURE:
      return "The network turned the password down: check it and try again.";
    default:
      return "The network didn't take the radio. Try again, or check the network's settings.";
  }
}

static void switchNetwork() {
  if (sw != Sw::Trying) return;
  uint32_t now = millis();
  if (!swAt) {
    if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;  // a search lets go of the radio first
    WiFi.scanDelete();
    swAt = swTryAt = now ? now : 1;
    swOld = netcfg::ssid();
    swOldPass = netcfg::password();
    swTries = 1;
    discWhy = 0;
    log_event("wifi: trying '%s' (chosen in the app); back to '%s' if it doesn't join", swSsid.c_str(), swOld.c_str());
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false);
    delay(200);
    swDisc = discN;
    WiFi.begin(swSsid.c_str(), swPass.c_str());
    return;
  }
  if (WiFi.status() == WL_CONNECTED && (uint32_t)WiFi.localIP() != 0 && WiFi.SSID() == swSsid) {
    bool other = swSsid != swOld;
    netcfg::saveWifi(swSsid, swPass);
    if (other) {
      forgetAps();
      noteAp(WiFi.BSSID(), WiFi.channel(), WiFi.RSSI());
    }
    swIp = WiFi.localIP().toString();
    log_event("wifi: now on '%s' at %s%s", swSsid.c_str(), swIp.c_str(), other ? "" : " (new password)");
    swPass = swOldPass = "";
    sw = Sw::Joined;
    if (wired()) WiFi.disconnect(false);  // Ethernet still comes first; the new network is saved for when it's out
    else WiFi.setAutoReconnect(true);
    seqN++;
    return;
  }
  // Refused: once more (an access point that's busy or roaming its clients turns a first try down),
  // then give up early when it's clearly the password or the network isn't there.
  if (discN != swDisc && discWhy != WIFI_REASON_ASSOC_LEAVE && now - swTryAt > 1000) {
    uint8_t r = discWhy;
    bool sure = r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || r == WIFI_REASON_HANDSHAKE_TIMEOUT || r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_NO_AP_FOUND;
    if (!(sure && swTries >= 2) && now - swAt < SWITCH_MS - 5000) {
      swTries++;
      swTryAt = now;
      swDisc = discN;
      WiFi.begin(swSsid.c_str(), swPass.c_str());
      return;
    }
  } else if (now - swAt < SWITCH_MS) {
    return;
  }
  uint8_t r = discWhy;
  swError = r ? whyNot(r) : "It didn't join in time. Check the password, and that the network is in range.";
  log_w("wifi: '%s' didn't join after %d tries (last reason %d): back to '%s'", swSsid.c_str(), swTries, r, swOld.c_str());
  swPass = swOldPass = "";
  sw = Sw::Failed;
  WiFi.disconnect(false);
  delay(100);
  if (!wired() && netcfg::hasWifi()) {
    WiFi.begin(netcfg::ssid().c_str(), netcfg::password().c_str());
    WiFi.setAutoReconnect(true);
  }
  seqN++;
}

// The networks around for the app's list: one background search (short pauses, like roaming's).
static void listNetworks() {
  if (netsRunning) {
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return;
    netsRunning = false;
    nets.clear();
    for (int i = 0; i < n; i++) {
      String s = WiFi.SSID(i);
      if (s.isEmpty() || s == "Shantyman-Setup") continue;
      int8_t rssi = WiFi.RSSI(i);
      bool lock = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
      auto it = std::find_if(nets.begin(), nets.end(), [&](const Net& x) { return x.ssid == s; });
      if (it == nets.end()) nets.push_back({s, rssi, lock});
      else if (rssi > it->rssi) it->rssi = rssi, it->lock = lock;
    }
    std::sort(nets.begin(), nets.end(), [](const Net& a, const Net& b) { return a.rssi > b.rssi; });
    if (nets.size() > 30) nets.resize(30);
    if (n >= 0) WiFi.scanDelete();
    netsAt = millis() ? millis() : 1;
    seqN++;
    return;
  }
  if (netsAt && millis() - netsAt > NETS_KEPT_MS) {  // not in every state message for ever
    netsAt = 0;
    nets.clear();
    nets.shrink_to_fit();
    seqN++;
  }
  if (!netsWanted || sw == Sw::Trying || netcfg::inSetupPortal() || WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;
  netsWanted = false;
  netsRunning = WiFi.scanNetworks(true, false, false, 120) == WIFI_SCAN_RUNNING;
  if (!netsRunning) {
    netsAt = millis() ? millis() : 1;  // couldn't search: an empty list rather than "searching" for ever
    seqN++;
  }
}

void wifiJson(JsonObject d) {
  d["wifiSsid"] = netcfg::ssid();
  if (netsAt || netsRunning || netsWanted) {
    JsonObject o = d["wifiNets"].to<JsonObject>();
    o["scanning"] = netsRunning || netsWanted;
    JsonArray a = o["list"].to<JsonArray>();
    for (auto& n : nets) {
      JsonObject x = a.add<JsonObject>();
      x["ssid"] = n.ssid;
      x["rssi"] = n.rssi;
      if (!n.lock) x["open"] = true;
    }
  }
  if (sw != Sw::Idle) {
    JsonObject j = d["wifiJoin"].to<JsonObject>();
    j["state"] = sw == Sw::Trying ? "trying" : sw == Sw::Joined ? "joined" : "failed";
    j["ssid"] = swSsid;
    if (sw == Sw::Failed) j["error"] = swError;
    if (sw == Sw::Joined) j["ip"] = swIp;
  }
}

static void noPowerSave() {
  static bool set = false;
  if (WiFi.status() != WL_CONNECTED) {
    set = false;
    return;
  }
  if (set) return;
  set = true;
  if (!WiFi.setSleep(false)) log_w("wifi: couldn't turn power saving off");
  // The access point's beacons (about 10 a second) going missing for 6 s drops the link (the
  // driver's default), and getting back on takes 10-15 s of refusals. On the bench it dropped every
  // few minutes like that at a good -64 dBm; a gap of up to 20 s is now ridden out instead.
  if (esp_err_t e = esp_wifi_set_inactive_time(WIFI_IF_STA, 20); e != ESP_OK) log_w("wifi: couldn't lengthen the beacon timeout (%d)", e);
  // Which Wi-Fi standard the access point agreed to, and how loud the radio may transmit.
  wifi_phy_mode_t phy = WIFI_PHY_MODE_LR;
  int8_t txq = 0;
  bool known = esp_wifi_sta_get_negotiated_phymode(&phy) == ESP_OK;
  esp_wifi_get_max_tx_power(&txq);
  mode = !known                     ? "unknown"
         : phy == WIFI_PHY_MODE_11B  ? "802.11b"
         : phy == WIFI_PHY_MODE_11G  ? "802.11g"
         : phy == WIFI_PHY_MODE_HT20 ? "Wi-Fi 4, 20 MHz"
         : phy == WIFI_PHY_MODE_HT40 ? "Wi-Fi 4, 40 MHz"
         : phy == WIFI_PHY_MODE_HE20 ? "Wi-Fi 6, 20 MHz"
                                     : "other";
  log_event("wifi: link is %s; transmit power up to %.1f dBm", mode, txq / 4.0);
}

void loop() {
  static bool listening = false;
  if (!listening) {
    listening = true;
    Network.onEvent(onWifiEvent);
  }
  noPowerSave();
  if (rejoin && sw != Sw::Trying) {
    rejoin = false;
    prepareWifi();
    if (!wired() && netcfg::hasWifi() && !netcfg::portalHeld()) {
      WiFi.disconnect(false);
      WiFi.begin(netcfg::ssid().c_str(), netcfg::password().c_str());
    }
  }
  if (deferred && millis() > BOOT_WINDOW_MS) {
    deferred = false;
    startPort();
  }
  keepTrying();
  checkRouter();
  linkLog();
  roam();
  listNetworks();
  switchNetwork();
  if (!changed) return;
  changed = false;
  if (ethIp) {
    log_i("ethernet: up at %s; Wi-Fi steps aside", ETH.localIP().toString().c_str());
    WiFi.setAutoReconnect(false);
    if (WiFi.isConnected()) WiFi.disconnect(false);  // keeps the saved network; the setup network (if open) stays
  } else {
    log_w("ethernet: down; back to Wi-Fi");
    WiFi.setAutoReconnect(true);
    if (netcfg::hasWifi() && !WiFi.isConnected()) WiFi.begin(netcfg::ssid().c_str(), netcfg::password().c_str());
  }
}

void apsJson(JsonArray out) {
  loadAps();
  bool on = !wired() && WiFi.status() == WL_CONNECTED;
  const uint8_t* cur = on ? WiFi.BSSID() : nullptr;
  for (int i = 0; i < apsN; i++) {
    JsonObject o = out.add<JsonObject>();
    o["id"] = apId(aps[i].b);
    o["ch"] = aps[i].ch;
    o["rssi"] = aps[i].rssi;
    if (cur && !memcmp(cur, aps[i].b, 6)) o["now"] = true;
    if (isPref(aps[i].b)) o["pref"] = true;
  }
  // A preferred one not heard since the list was cleared still shows, so it can be unset.
  if (hasPref()) {
    bool listed = false;
    for (int i = 0; i < apsN; i++) listed |= !memcmp(aps[i].b, pref, 6);
    if (!listed) {
      JsonObject o = out.add<JsonObject>();
      o["id"] = apId(pref);
      o["pref"] = true;
    }
  }
}

bool wired() { return ethIp && (uint32_t)ETH.localIP() != 0; }
bool up() { return wired() || WiFi.status() == WL_CONNECTED; }
IPAddress ip() {
  if (wired()) return ETH.localIP();
  return WiFi.status() == WL_CONNECTED ? WiFi.localIP() : IPAddress((uint32_t)0);
}
IPAddress mask() { return wired() ? ETH.subnetMask() : WiFi.subnetMask(); }
const char* kind() { return wired() ? "ethernet" : WiFi.status() == WL_CONNECTED ? "wifi" : "none"; }

}  // namespace netlink
