#include "netlink.h"

#include <ETH.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <lwip/inet.h>
#include <ping/ping_sock.h>

#include <atomic>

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

// Access points the radio has joined since it started. A network that hides its name sends beacons
// with a blank one, so a search can't tell it's ours by name; by one of these addresses it can.
uint8_t knownAp[4][6];
int knownApN = 0;
void rememberAp(const uint8_t* b) {
  if (!b) return;
  for (int i = 0; i < knownApN; i++)
    if (!memcmp(knownAp[i], b, 6)) return;
  memmove(knownAp[1], knownAp[0], 6 * 3);  // newest first; the oldest of four goes
  memcpy(knownAp[0], b, 6);
  if (knownApN < 4) knownApN++;
}
// The access point that last dropped or refused the radio, and when: for 15 minutes another one
// that's heard is joined in its place (one access point's 2.4 GHz radio was seen going off the air for minutes
// at a time, again and again, while the other stayed up).
uint8_t droppedBy[6];
uint32_t droppedAt = 0;
bool recentlyDropped(const uint8_t* b) { return droppedAt && b && millis() - droppedAt < 15 * 60000 && !memcmp(droppedBy, b, 6); }
// Any access point that drops or refuses the radio goes on that list, with the address Wi-Fi gives
// with the disconnect: after "lock to access point" in UniFi, the other access points refuse it
// (AUTH_FAIL), and the strongest one heard was always one of those.
void onWifiEvent(arduino_event_id_t e, arduino_event_info_t info) {
  if (e != ARDUINO_EVENT_WIFI_STA_DISCONNECTED) return;
  const auto& d = info.wifi_sta_disconnected;
  static const uint8_t none[6] = {};
  // Not our own leaving (8), and not "no access point found" / "leaving" (no access point to name).
  if (d.reason == 8 || d.reason == 36 || d.reason == 201 || !memcmp(d.bssid, none, 6)) return;
  memcpy(droppedBy, d.bssid, 6);
  droppedAt = millis() ? millis() : 1;
}
bool isKnownAp(const uint8_t* b) {
  for (int i = 0; i < knownApN; i++)
    if (b && !memcmp(knownAp[i], b, 6)) return true;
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
  if (wired() || WiFi.status() == WL_CONNECTED || !netcfg::hasWifi() || netcfg::portalHeld()) {
    dropped = WiFi.status() == WL_CONNECTED;
    since = 0;
    return;
  }
  // After a drop the first try comes at 3 s: the Wi-Fi chip's own reconnecting kept saying "no
  // access point" for half a minute while our own search found one at once (two access points of
  // about the same strength, the radio moving between them). Then every 30 s.
  static bool tried = false;
  uint32_t now = millis();
  if (!since) {
    since = now ? now : 1;
    tried = false;
  }
  if (now - since < (tried || !dropped ? 30000u : 3000u)) return;
  since = now ? now : 1;
  tried = true;
  // The Wi-Fi chip's own reconnecting stays out of the way while we search: its attempts cut the
  // search short (one or two networks heard where a quiet search hears a dozen).
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false);  // the setup network, if open, stays
  // Look for it ourselves (about 1.5 s; only while off Wi-Fi): the log then says whether the
  // network was heard at all, where and how strong, and we go straight to the strongest access
  // point on its channel rather than leaving the search to the Wi-Fi chip again.
  String want = netcfg::ssid();
  int n = WiFi.scanNetworks(false, true, false, 120);  // hidden ones too
  int best = -1, seen = 0;
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) != want && !(WiFi.SSID(i).isEmpty() && isKnownAp(WiFi.BSSID(i)))) continue;
    seen++;
    // Strongest, but not the one that just dropped us if there's another.
    bool iBad = recentlyDropped(WiFi.BSSID(i)), bestBad = best >= 0 && recentlyDropped(WiFi.BSSID(best));
    if (best < 0 || (bestBad && !iBad) || (iBad == bestBad && WiFi.RSSI(i) > WiFi.RSSI(best))) best = i;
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
  } else {
    // The access point it last stayed on, by address and channel: a search catches only some of the
    // networks around (seen missing one access point's networks while hearing its others), and a
    // join aimed at one access point doesn't need the search to have heard it.
    uint8_t last[6];
    int lastCh = 0;
    {
      Preferences p;
      if (p.begin("net", true)) {
        if (p.getBytes("apB", last, 6) == 6) lastCh = p.getUChar("apC", 0);
        p.end();
      }
    }
    // Even if it's the one that just dropped us: nothing else was heard to try instead.
    if (lastCh) {
      char b[18];
      snprintf(b, sizeof b, "%02X:%02X:%02X:%02X:%02X:%02X", last[0], last[1], last[2], last[3], last[4], last[5]);
      log_w("wifi: not connected; '%s' not heard (%d other networks were): trying %s on channel %d, where it last stayed",
            want.c_str(), n < 0 ? 0 : n, b, lastCh);
      for (int i = 0; i < n && i < 8; i++)
        log_w("wifi:   heard '%s' (%s) on channel %d at %d dBm", WiFi.SSID(i).c_str(), WiFi.BSSIDstr(i).c_str(), WiFi.channel(i), WiFi.RSSI(i));
      WiFi.scanDelete();
      WiFi.begin(want.c_str(), netcfg::password().c_str(), lastCh, last);
      WiFi.setAutoReconnect(true);
      return;
    }
    log_w("wifi: not connected; '%s' not heard (%d other networks were): trying again", want.c_str(), n < 0 ? 0 : n);
    for (int i = 0; i < n && i < 8; i++)
      log_w("wifi:   heard '%s' (%s) on channel %d at %d dBm", WiFi.SSID(i).c_str(), WiFi.BSSIDstr(i).c_str(), WiFi.channel(i), WiFi.RSSI(i));
    WiFi.scanDelete();
    WiFi.begin(want.c_str(), netcfg::password().c_str());
    WiFi.setAutoReconnect(true);
  }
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
  if (wired() || WiFi.status() != WL_CONNECTED) {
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
    rememberAp(WiFi.BSSID());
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
  constexpr int WEAK_DBM = -70, BETTER_BY_DB = 8;
  constexpr uint32_t WEAK_FOR_MS = 60000, EVERY_MS = 120000;
  constexpr uint32_t LISTEN_MS = 60;  // per channel (the default is 120)
  static uint32_t weakSince = 0, lastLook = 0;
  static bool looking = false;
  uint32_t now = millis();
  if (wired() || WiFi.status() != WL_CONNECTED || netcfg::portalHeld()) {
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
    int curRssi = sampledRssi, best = -1;
    for (int i = 0; i < n; i++) {
      const uint8_t* b = WiFi.BSSID(i);
      if (WiFi.SSID(i) != want && !(WiFi.SSID(i).isEmpty() && isKnownAp(b))) continue;
      if (cur && !memcmp(b, cur, 6)) {
        curRssi = WiFi.RSSI(i);  // the same search's reading of where we are: a fair comparison
        continue;
      }
      if (recentlyDropped(b)) continue;
      if (best < 0 || WiFi.RSSI(i) > WiFi.RSSI(best)) best = i;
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
  if (!sampledRssi || sampledRssi > WEAK_DBM) {
    weakSince = 0;
    return;
  }
  if (!weakSince) weakSince = now ? now : 1;
  if (now - weakSince < WEAK_FOR_MS || (lastLook && now - lastLook < EVERY_MS)) return;
  lastLook = now ? now : 1;
  if (WiFi.scanNetworks(true, true, false, LISTEN_MS) == WIFI_SCAN_RUNNING) looking = true;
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
  if (rejoin) {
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

bool wired() { return ethIp && (uint32_t)ETH.localIP() != 0; }
bool up() { return wired() || WiFi.status() == WL_CONNECTED; }
IPAddress ip() {
  if (wired()) return ETH.localIP();
  return WiFi.status() == WL_CONNECTED ? WiFi.localIP() : IPAddress((uint32_t)0);
}
IPAddress mask() { return wired() ? ETH.subnetMask() : WiFi.subnetMask(); }
const char* kind() { return wired() ? "ethernet" : WiFi.status() == WL_CONNECTED ? "wifi" : "none"; }

}  // namespace netlink
