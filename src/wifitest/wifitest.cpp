// Wi-Fi bench test (env wifitest): Wi-Fi and nothing else, to tell whether the radio's dropouts
// come from the rest of the firmware keeping the main chip busy or from the Wi-Fi side itself.
// Uses the network saved by the real firmware (NVS "net"), joins it, and logs:
//   - every join and drop, with the access point, channel and signal;
//   - while off the network, a search every 30 s: every network heard, with channel and signal;
//   - the signal every 10 s while joined.
// Flash with: pio run -e wifitest -t upload   (the web files and settings are left alone)
// Then put the radio back with: pio run -e shantyman -t upload
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>

static String ssid, pass;
// Pin to one access point: build with -DWIFITEST_BSSID=0x9A,0x2A,... and -DWIFITEST_CH=n.
#ifdef WIFITEST_BSSID
static uint8_t pin[6] = {WIFITEST_BSSID};
#define JOIN() WiFi.begin(ssid.c_str(), pass.c_str(), WIFITEST_CH, pin)
#else
#define JOIN() WiFi.begin(ssid.c_str(), pass.c_str())
#endif
static volatile int lastReason = 0;

static void onEvent(arduino_event_id_t e, arduino_event_info_t info) {
  if (e == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) lastReason = info.wifi_sta_disconnected.reason;
}

static void search() {
  uint32_t t = millis();
  int n = WiFi.scanNetworks(false, true, false, 120);
  Serial.printf("[%lu] search (%lu ms): %d networks\n", millis() / 1000, millis() - t, n);
  for (int i = 0; i < n; i++)
    Serial.printf("    '%s' %s ch %d %d dBm\n", WiFi.SSID(i).c_str(), WiFi.BSSIDstr(i).c_str(), WiFi.channel(i), WiFi.RSSI(i));
  WiFi.scanDelete();
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Preferences p;
  p.begin("net", true);
  ssid = p.getString("ssid", "");
  pass = p.getString("pass", "");
  p.end();
  Serial.printf("\nwifitest: network '%s'\n", ssid.c_str());
  WiFi.onEvent(onEvent);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  search();
  JOIN();
}

void loop() {
  static bool was = false;
  static uint32_t since = 0, lastSearch = 0, lastRssi = 0;
  bool on = WiFi.status() == WL_CONNECTED;
  uint32_t now = millis();
  if (on && !was) {
    since = now;
    WiFi.setSleep(false);
    Serial.printf("[%lu] JOINED %s ch %d %d dBm ip %s\n", now / 1000, WiFi.BSSIDstr().c_str(), WiFi.channel(), WiFi.RSSI(),
                  WiFi.localIP().toString().c_str());
  } else if (!on && was) {
    Serial.printf("[%lu] DROPPED after %lu s (reason %d)\n", now / 1000, (now - since) / 1000, lastReason);
  }
  was = on;
  if (on && now - lastRssi >= 10000) {
    lastRssi = now;
    Serial.printf("[%lu] joined %lu s, ch %d %d dBm\n", now / 1000, (now - since) / 1000, WiFi.channel(), WiFi.RSSI());
  }
  // Searches only while off the network: a search while joined takes the radio off its channel
  // for ~3 s, which could be what drops it.
  if (!on && now - lastSearch >= 30000) {
    lastSearch = now;
    search();
    JOIN();
  }
  delay(50);
}
