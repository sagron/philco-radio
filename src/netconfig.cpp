#include "netconfig.h"

#include <DNSServer.h>
#include <Preferences.h>
#include <WiFi.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif

namespace netcfg {

static String s_ssid, s_pass, s_wiim, s_ui;
static bool portal = false;
static DNSServer dns;

static bool isPlaceholder(const char* v) { return !v || !*v || strncmp(v, "your-", 5) == 0; }

void load() {
  Preferences p;
  p.begin("net", true);
  s_ssid = p.getString("ssid", isPlaceholder(WIFI_SSID) ? "" : WIFI_SSID);
  s_pass = p.getString("pass", isPlaceholder(WIFI_SSID) ? "" : WIFI_PASSWORD);
  s_wiim = p.getString("wiim", WIIM_HOST);
  s_ui = p.getString("ui", UI_PASSWORD);
  p.end();
}

String ssid() { return s_ssid; }
String password() { return s_pass; }
String wiimHost() { return s_wiim; }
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
  p.end();
  load();
  return true;
}

void setWiimHost(const String& host) {
  Preferences p;
  p.begin("net", false);
  p.putString("wiim", host);
  p.end();
  s_wiim = host;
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

void startSetupPortal() {
  if (portal) return;
  portal = true;
  // AP+STA: keep trying the saved network in the background, and allow a WiFi scan.
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("Philco-Setup");
  if (hasWifi()) WiFi.begin(s_ssid.c_str(), s_pass.c_str());
  WiFi.scanNetworks(true);  // async; results served at /api/scan
  dns.start(53, "*", WiFi.softAPIP());  // every name resolves to us -> phone shows the page
  log_w("Setup network 'Philco-Setup' at %s", WiFi.softAPIP().toString().c_str());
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

void loopSetupPortal() {
  if (portal) dns.processNextRequest();
}

}  // namespace netcfg
