#include "netlink.h"

#include <ETH.h>
#include <WiFi.h>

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

// The framework's own reconnecting gives up after some failures (a timeout, an access point it
// couldn't find): with a network of several access points that happens now and then, and the
// radio stayed off the network until restarted. So: off Wi-Fi for 30 s, try again (not while a
// cable is in, or while the setup page is joining a network).
static void keepTrying() {
  static uint32_t since = 0;
  if (wired() || WiFi.status() == WL_CONNECTED || !netcfg::hasWifi() || netcfg::portalHeld()) {
    since = 0;
    return;
  }
  uint32_t now = millis();
  if (!since) since = now ? now : 1;
  if (now - since < 30000) return;
  since = now ? now : 1;
  WiFi.disconnect(false);  // the setup network, if open, stays
  // Look for it ourselves (about 1.5 s; only while off Wi-Fi): the log then says whether the
  // network was heard at all, where and how strong, and we go straight to the strongest access
  // point on its channel rather than leaving the search to the Wi-Fi chip again.
  String want = netcfg::ssid();
  int n = WiFi.scanNetworks(false, false, false, 120);
  int best = -1, seen = 0;
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) != want) continue;
    seen++;
    if (best < 0 || WiFi.RSSI(i) > WiFi.RSSI(best)) best = i;
  }
  if (best >= 0) {
    uint8_t bssid[6];
    memcpy(bssid, WiFi.BSSID(best), 6);
    int ch = WiFi.channel(best), rssi = WiFi.RSSI(best);
    log_w("wifi: not connected; '%s' heard from %d access point(s), best on channel %d at %d dBm: joining it", want.c_str(), seen, ch, rssi);
    WiFi.scanDelete();
    WiFi.begin(want.c_str(), netcfg::password().c_str(), ch, bssid);
  } else {
    log_w("wifi: not connected; '%s' not heard (%d other networks were): trying again", want.c_str(), n < 0 ? 0 : n);
    WiFi.scanDelete();
    WiFi.begin(want.c_str(), netcfg::password().c_str());
  }
}

// The radio is on mains power: Wi-Fi power saving only costs. With it on (the framework's default)
// the Wi-Fi chip dozes between beacons and the access point holds packets for it, so replies to
// the radio's own requests (the WiiM, station lookups) arrive late and those requests time out.
// Set on each connection, since a reconnect can bring the default back.
static void noPowerSave() {
  static bool set = false;
  if (WiFi.status() != WL_CONNECTED) {
    set = false;
    return;
  }
  if (set) return;
  set = true;
  if (!WiFi.setSleep(false)) log_w("wifi: couldn't turn power saving off");
}

void loop() {
  noPowerSave();
  if (deferred && millis() > BOOT_WINDOW_MS) {
    deferred = false;
    startPort();
  }
  keepTrying();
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
