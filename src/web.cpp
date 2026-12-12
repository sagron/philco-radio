#include "web.h"
#include "logbuf.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <mutex>
#include <AsyncJson.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <esp_random.h>
#include <time.h>

#include <string>
#include <vector>

#include "app_state.h"
#include "commands.h"
#include "config.h"
#include "dial.h"
#include "downloads.h"
#include "net_task.h"
#include "settings.h"
#include "storage.h"
#include "netconfig.h"
#include "cloud.h"
#include "ha.h"
#include "ha_links.h"
#include "light_color.h"
#include "light_scenes.h"
#include "moods.h"
#include "overrides.h"
#include "wxalerts.h"
#include "outage.h"
#include "lights.h"
#include "rollback.h"
#include "panel.h"
#include "knobs.h"
#include "lights.h"
#include "light_fx.h"
#include "library.h"
#include "guest_links.h"
#include "secure/accounts.h"
#include "secure/secure.h"
#include "link_proto.h"
#include "music_in.h"
#include "radio.h"
#include "local_stations.h"
#include "weather.h"
#include "subnets.h"
#include "announce.h"
#include "fw_update.h"
#include "inputs.h"
#include "ir.h"
#include "tuner.h"
#include "tuner_logic.h"
#include "selftest.h"
#include "sked_update.h"
#include "hub_logic.h"
#include "stream_health.h"
#include "wake.h"
#include "netlink.h"
#include "art.h"
#include "mem.h"
#include <esp_heap_caps.h>
#include <memory>

using shantyman::Band;

namespace web {

// The radio's own web server. On the ESP32-P4 nothing on any network reaches it: it listens
// on the loopback address only, behind the HTTPS front end on 443, plus Shantyman-Setup
// network's address while that first-time setup network is up.
class RadioWebServer : public AsyncWebServer {
 public:
  explicit RadioWebServer(uint16_t port) : AsyncWebServer(port), _port(port) {}
  // Listen on one address only (the base class would listen on all of them).
  AsyncServer* listenOn(IPAddress ip) {
    AsyncServer* a = new AsyncServer(ip, _port);
    a->onClient([](void* s, AsyncClient* c) {
      if (!c) return;
      c->setRxTimeout(3);
      if (!AsyncWebServerRequest::create(static_cast<AsyncWebServer*>(s), c)) { c->abort(); delete c; }
    }, this);
    a->setNoDelay(true);
    a->begin();
    return a;
  }
 private:
  uint16_t _port;
};
// The default sound profile's index (its name is kept, so it follows renames and removals: gone = the first).
static int profileDefaultIndex() {
  for (size_t i = 0; i < profiles.size(); i++)
    if (profiles[i].name.equalsIgnoreCase(state.profileDefault)) return (int)i;
  return 0;
}
static RadioWebServer server(80);
static AsyncServer* setupListener = nullptr;
static AsyncWebSocket ws("/ws");
static AsyncWebSocket wsg("/wsg");  // guests: same state, limited commands
// The inner server's guest token: changed on the main loop, checked by both web tasks.
static std::mutex guestMu;
static String guestSession;  // under guestMu
static String guestKey() {
  std::lock_guard<std::mutex> l(guestMu);
  return guestSession;
}
static String newToken();
static void newGuestKey() {
  String k = newToken();
  std::lock_guard<std::mutex> l(guestMu);
  guestSession = k;
}
static const char* announceUploadError = "";  // why the last recording upload was refused
// State and visualizer frames go to owners and guests alike.
String guestStateJson(const String& full) {
  JsonDocument d;
  if (deserializeJson(d, full)) return "{}";
  for (const char* k : {"ha", "haLinks", "cloud", "alerts", "fw", "ip", "host", "local", "zip", "wiimHost", "wiimSubnets", "amps", "wifi6", "wifiMode", "aps", "wifiSsid", "wifiNets", "wifiJoin", "findMe",
                        "ampHost", "ampHow", "test", "alarm", "announce", "rooms", "sked", "streams", "wxCfg", "mainsCfg", "dl"})
    d.remove(k);
  if (d["guest"].is<JsonObject>()) d["guest"].remove("key");
  for (JsonObject m : d["moods"]["list"].as<JsonArray>()) m.remove("links");  // which devices in the house a mood switches
  String out;
  serializeJson(d, out);
  return out;
}

static void sendAll(const String& s) {
  if (ws.count()) ws.textAll(s);
  if (wsg.count()) {
    // Visualizer frames go out as they are; the state is trimmed for guests.
    if (s.startsWith("{\"type\":\"state\"")) wsg.textAll(guestStateJson(s));
    else wsg.textAll(s);
  }
}
static volatile uint32_t musicWantedAt = 0;
static String sessionToken;
static String uiPassword;

// Web handlers run in the network task. They never touch state directly: commands are
// queued here and executed by web::loop() on the main loop.
struct WebCmd {
  char json[384];
  uint8_t role;        // shantyman::Role: guests (/wsg) get the everyday controls, members all but admin settings
  char profiles[100];  // the screen's active profiles (or a voice link's), comma-separated: whose own scenes and moods
};
static QueueHandle_t cmdQueue;
static SemaphoreHandle_t pendingLock;

// Replies built from what the main loop owns (the state, stream health, the control map) are made
// on the main loop and handed over finished: a web request (async_tcp task) asks, waits a moment,
// and sends that copy, so nothing is read while the main loop is changing it. Under pendingLock.
struct Snapshot {
  String body;
  uint32_t at = 0;        // when it was made
  uint32_t wantedAt = 0;  // a request is waiting for a newer one
};
static Snapshot snapState, snapHealth, snapControls;
static String snapshotFor(Snapshot& s) {  // web task
  const uint32_t asked = millis();
  for (;;) {
    xSemaphoreTake(pendingLock, portMAX_DELAY);
    bool fresh = s.at && (int32_t)(s.at - asked) > -1000 && !s.body.isEmpty();
    if (fresh || millis() - asked > 2000) {
      String out = s.body;  // copied under the lock
      xSemaphoreGive(pendingLock);
      return out;
    }
    s.wantedAt = asked | 1;
    xSemaphoreGive(pendingLock);
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
static void keepSnapshot(Snapshot& s, String body) {  // main loop
  xSemaphoreTake(pendingLock, portMAX_DELAY);
  s.body = std::move(body);
  s.at = millis() | 1;
  s.wantedAt = 0;
  xSemaphoreGive(pendingLock);
}
static bool snapshotWanted(Snapshot& s) {  // main loop
  xSemaphoreTake(pendingLock, portMAX_DELAY);
  bool w = s.wantedAt != 0;
  xSemaphoreGive(pendingLock);
  return w;
}

String stateSnapshot() { return snapshotFor(snapState); }

static String pendingStations;
static String pendingRestore;
static String pendingControls;
static volatile bool pendingRestart = false;
static volatile uint32_t setupJoinAt = 0;  // Save on the setup page: joining the home Wi-Fi since then
static volatile bool setupDone = false;     // the phone was shown the address
static volatile bool pendingWifiReset = false;

static String newToken() {
  char buf[33];
  for (int i = 0; i < 16; i++) snprintf(buf + i * 2, 3, "%02x", (unsigned)(esp_random() & 0xFF));
  return String(buf);
}

static String stateJson() {
  JsonDocument d;
  d["type"] = "state";
  d["power"] = state.power;
  d["source"] = sourceName(state.source);
  d["band"] = shantyman::bandInfo(state.band).name;
  d["khz"] = state.currentKhz();
  JsonObject khz = d["bandKhz"].to<JsonObject>();
  for (int b = 0; b < shantyman::BAND_COUNT; b++) khz[shantyman::BANDS[b].name] = state.khz[b];
  JsonArray favs = d["favorites"].to<JsonArray>();
  for (uint32_t f : state.favorites[static_cast<int>(state.band)]) favs.add(f);
  d["volume"] = state.volume;
  d["muted"] = state.muted;
  ha::addStatus(d["ha"].to<JsonObject>());
  halinks::addStatus(d["haLinks"].to<JsonObject>());
  cloud::addStatus(d["cloud"].to<JsonObject>());
  // Things an admin should know about: a failed update, a version that was rolled back, a
  // certificate that is close to expiring or failing to renew. The pages show them to admins.
  JsonArray alerts = d["alerts"].to<JsonArray>();
  if (rollback::notice().length()) {
    JsonObject a = alerts.add<JsonObject>();
    a["id"] = "rollback";
    a["text"] = rollback::notice();
  }
  if (fwupdate::lastError().length()) {
    JsonObject a = alerts.add<JsonObject>();
    a["id"] = "update";
    a["text"] = fwupdate::lastError();
  }
  if (settings::notice().length()) {
    JsonObject a = alerts.add<JsonObject>();
    a["id"] = "settings";
    a["text"] = settings::notice();
  }
  secure::addAlerts(alerts);
  if (netcfg::oldIp().length()) {
    JsonObject a = alerts.add<JsonObject>();
    a["id"] = "ip";
    a["text"] = "The radio's address changed from " + netcfg::oldIp() + " to " + netlink::ip().toString() +
                ". Bookmarks, home-screen icons and printed guest cards with the old address won't work: reprint guest cards, and "
                "reserve the address for the radio in your router so it stays the same.";
  }
  d["volStep"] = state.volStep;
  d["ip"] = netlink::ip().toString();
  d["link"] = netlink::kind();  // "ethernet" or "wifi"
  d["radioId"] = cloud::radioId();
  {  // this radio's own internet name with a real certificate, once it works on this network
    String n = cloud::secureName();
    if (n.length()) d["secureUrl"] = "https://" + n;
  }  // pages use it to follow the radio to a new address (Find my radio)
  d["host"] = netcfg::liveHostName() + ".local";
  d["hostAuto"] = netcfg::hostFollowsName();
  d["wifi6"] = netlink::wifi6();
  d["wifiMode"] = netlink::linkMode();
  netlink::apsJson(d["aps"].to<JsonArray>());
  netlink::wifiJson(d.as<JsonObject>());
  d["findMe"] = netcfg::findMeAllowed();
  JsonObject g = d["guest"].to<JsonObject>();
  g["on"] = state.guestOn;
  g["open"] = state.guestOpen;
  g["maxVol"] = state.guestMaxVol;
  g["hours"] = state.guestHours;
  g["count"] = wsg.count();
  d["treble"] = state.treble;
  d["bass"] = state.bass;
  d["sub"] = state.subOn;
  d["profile"] = state.profile;
  d["profileModified"] = state.profileModified;
  d["profileDefault"] = profileDefaultIndex();
  JsonArray pr = d["profiles"].to<JsonArray>();
  for (const auto& p : profiles) pr.add(p.name);
  d["brightness"] = state.brightness;
  d["drawerLight"] = state.drawerLight;
  {  // Stage 2 receiver: fitted, which bands play over the air, and the signal while it plays
    JsonObject tn = d["tuner"].to<JsonObject>();
    tn["fitted"] = tuner::fitted();
    tn["bands"] = state.tunerBands;
    if (radio::overTheAir()) {
      tuner::Signal g = tuner::signal();
      tn["air"] = true;
      tn["rssi"] = g.rssi;
      tn["snr"] = g.snr;
      tn["bars"] = shantyman::tunerBars(state.band, g.rssi, g.snr);
      if (g.stereo) tn["stereo"] = true;
    }
    if (tuner::scanning() || tuner::scanDone()) {  // the band scan: progress, then what it found
      JsonObject sc = tn["scan"].to<JsonObject>();
      shantyman::Band sb = tuner::scanBand();
      sc["band"] = shantyman::bandInfo(sb).name;
      if (tuner::scanning()) sc["pct"] = tuner::scanPercent();
      JsonArray f = sc["found"].to<JsonArray>();
      for (const auto& h : tuner::scanFound()) {
        JsonObject o = f.add<JsonObject>();
        o["khz"] = h.khz;
        o["bars"] = shantyman::tunerBars(sb, h.rssi, h.snr);
        String n = radio::stationNameAt(sb, h.khz);
        if (n.length()) o["name"] = n;
      }
    }
  }
  d["drawerBright"] = state.drawerBright;
  for (int a = 0; a < AMB_COUNT; a++) state.amb[a].toJson(d[ambName(a)].to<JsonObject>());  // each light zone's look
  {  // the light zones that are set up: [{id, name, leds, rev, out, pin, look...}]
    JsonArray zs = d["zones"].to<JsonArray>();
    for (int a = 0; a < AMB_COUNT; a++) {
      if (!state.amb[a].used) continue;
      JsonObject z = zs.add<JsonObject>();
      state.amb[a].setupJson(z, a);
      state.amb[a].toJson(z["look"].to<JsonObject>());
    }
  }
  scenes::addStatus(d["scenes"].to<JsonObject>());
  moods::addStatus(d["moods"].to<JsonObject>());
  accounts::nameOwners(d["scenes"]["list"]);  // shared ones say whose they are
  accounts::nameOwners(d["moods"]["list"]);
  d["genre"] = radio::playingGenre();
  {  // what the lights look like right now (for voice control and the scene list)
    int m = lights::colorMode();
    JsonObject ln = d["lightNow"].to<JsonObject>();
    ln["mode"] = m;
    ln["dial"] = shantyman::rgbwToHex(state.ledColor[m][0]).c_str();
    ln["drawer"] = shantyman::rgbwToHex(state.ledColor[m][1]).c_str();
    ln["fx"] = shantyman::lightFxName((shantyman::LightFx)state.ledFx[m]);
    ln["back"] = shantyman::rgbwToHex(state.amb[AMB_BACK].color).c_str();
    ln["floor"] = shantyman::rgbwToHex(state.amb[AMB_FLOOR].color).c_str();
  }
  JsonObject leds = d["leds"].to<JsonObject>();
  leds["sw"] = state.ledSw;
  leds["am"] = state.ledAm;
  leds["drawer"] = state.ledDrawer;
  leds["rev"] = state.ledRev;
  JsonArray fxa = leds["fx"].to<JsonArray>(), amt = leds["fxAmt"].to<JsonArray>(), spd = leds["fxSpeed"].to<JsonArray>();
  for (int m = 0; m < 7; m++) {
    fxa.add(shantyman::lightFxName((shantyman::LightFx)state.ledFx[m]));
    amt.add(state.ledFxAmt[m]);
    spd.add(state.ledFxSpeed[m]);
  }
  leds["music"] = music::features().present;  // the line-in ADC is fitted
  JsonArray lc = leds["colors"].to<JsonArray>();
  for (auto& m : state.ledColor) {
    JsonArray pair = lc.add<JsonArray>();
    pair.add(m[0]);
    pair.add(m[1]);
  }
  leds["max"] = LED_MAX;
  leds["lines"] = shantyman::LED_CHAINS - 1;  // data pins a strip zone may have to itself
  JsonArray busy = leds["busy"].to<JsonArray>();  // pins a light may not use (the board's, the controls')
  for (int p = 0; p <= 54; p++) if (inputs::pinBusy(p)) busy.add(p);
  JsonArray own = leds["boardPins"].to<JsonArray>();  // the board's own pins, for the controls editor
  for (int p = 0; p <= 54; p++) if (inputs::pinReserved(p)) own.add(p);
  d["balance"] = state.balance;
  d["channelMode"] = state.channelMode;
  d["subCross"] = state.subCross;
  d["subPhase"] = state.subPhase180 ? 180 : 0;
  d["subDelay"] = state.subDelay;
  d["bassMains"] = state.bassToMains;
  d["roomOutput"] = state.roomOutput;
  d["fixedVolume"] = state.fixedVolume;
  d["tvInput"] = state.tvInput;
  d["hasPhono"] = state.hasPhono;
  d["hasSub"] = state.hasSub;
  d["usbDrive"] = state.usbDrive;
  d["mediaServers"] = state.mediaServers;
  d["roomsBusy"] = net::roomsBusy();
  d["presetsBusy"] = net::presetsBusy();
  JsonArray wp = d["wiimPresets"].to<JsonArray>();
  for (const auto& p : net::presets()) {
    JsonObject o = wp.add<JsonObject>();
    o["n"] = p.number;
    o["name"] = p.name;
    o["src"] = p.source;
  }
  JsonArray rooms = d["rooms"].to<JsonArray>();
  for (const auto& r : net::rooms()) {
    JsonObject o = rooms.add<JsonObject>();
    o["name"] = r.name;
    o["ip"] = r.ip;
    o["grouped"] = r.grouped;
  }
  d["onStation"] = state.onStation;
  d["station"] = state.stationName;
  {  // music played straight to the WiiM (Google Cast, Alexa, AirPlay…)
    JsonObject c = d["cast"].to<JsonObject>();
    c["from"] = state.castFrom;
    c["wake"] = state.castWake;
    c["offMin"] = state.castOffMin;
    c["speaker"] = state.wiimName;
  }
  d["localStation"] = state.localStation;
  local::addStatus(d["local"].to<JsonObject>());
  local::addPlace(d["place"].to<JsonObject>());
  weather::addState(d["wx"].to<JsonObject>());
  wxalerts::addState(d.as<JsonObject>());          // weather alerts: everyone
  wxalerts::addConfig(d["wxCfg"].to<JsonObject>());  // their settings (not for guests)
  outage::addState(d.as<JsonObject>());               // a power cut: everyone
  outage::addConfig(d["mainsCfg"].to<JsonObject>());  // the cabinet battery's settings (not for guests)
  d["internetIdx"] = state.internetIdx;
  d["ctlRev"] = panel::revision();
  if (LittleFS.exists("/vis-custom.js")) d["visCustom"] = (int)LittleFS.open("/vis-custom.js").size();  // your own display effects
  {  // touchscreen buttons for the display
    const auto& cmap = panel::map();
    if (cmap.touchCount) {
      JsonArray tb = d["touch"].to<JsonArray>();
      for (int t = 0; t < cmap.touchCount && t < shantyman::MAX_TOUCH; t++) tb.add(cmap.touchName[t].c_str());
    }
  }
  knobs::addStatus(d["knobs"].to<JsonArray>());
  d["nowPlaying"] = state.nowPlaying;
  JsonObject np = d["np"].to<JsonObject>();
  np["title"] = state.npTitle;
  np["artist"] = state.npArtist;
  if (state.rdsPty.length()) np["genre"] = state.rdsPty;  // FM RDS programme type
  np["album"] = state.npAlbum;
  np["art"] = state.npArt;
  np["pos"] = state.npPosMs;
  np["dur"] = state.npDurMs;
  np["playing"] = state.npPlaying;
  d["streamError"] = state.streamError;
  d["streamFallback"] = state.streamFallback;
  d["noInternet"] = state.noInternet;
  d["netOk"] = state.netOk;
  d["pairing"] = state.pairing;
  d["dialHomed"] = dial::homed();
  d["frontPanel"] = inputs::ok();  // false until Stage 1.5 (buttons, knobs, pointer, lights)
  d["utcMinute"] = radio::utcMinute();
  d["sleepSet"] = state.sleepSet;
  d["sleepMin"] = state.sleepAt ? (int)(((int32_t)(state.sleepAt - millis()) + 59999) / 60000) : 0;
  d["dialPos"] = dial::position();
  d["wiimHost"] = netcfg::wiimHost();
  d["ampHost"] = net::ampHost();
  d["ampName"] = net::ampName();
  d["ampHow"] = net::ampHow();
  d["ampBusy"] = net::ampBusy();
  d["wiimSubnets"] = netcfg::wiimSubnets();
  JsonArray ac = d["amps"].to<JsonArray>();
  for (const auto& a : net::ampCandidates()) {
    JsonObject o = ac.add<JsonObject>();
    o["ip"] = a.ip;
    o["name"] = a.name;
    o["mine"] = !a.id.isEmpty() && a.id == netcfg::wiimId();
  }
  d["zip"] = state.zip;
  d["stRev"] = radio::revision();
  sked::addStatus(d["sked"].to<JsonObject>());
  streams::addStatus(d["streams"].to<JsonObject>());
  fwupdate::addStatus(d["fw"].to<JsonObject>());
  downloads::addStatus(d["dl"].to<JsonObject>());  // downloads and the SD card
  wake::addStatus(d["alarm"].to<JsonObject>());
  announce::addStatus(d["announce"].to<JsonObject>());
  if (selftest::active()) selftest::addStatus(d["test"].to<JsonObject>());
  JsonArray cal = d["cal"].to<JsonArray>();
  for (const auto& p : dial::map().points(state.band)) {
    JsonArray pt = cal.add<JsonArray>();
    pt.add(p.khz);
    pt.add(p.steps);
  }
  String out;
  serializeJson(d, out);
  return out;
}

// Who may do what: shantyman::commandAllowed (guests: listen, change what's playing, volume up to a
// limit; members: all but network, guest-access, firmware and restart settings; admins: all).
// Guest QR codes (guestlinks): each one lasts state.guestHours from when it was shown. Every half
// minute, codes and saved links past their time go, and so do the guests who came in with them.
static void signOutGuests() {
  for (auto& id : guestlinks::clearCodes()) secure::endLinkSessions(id);
  newGuestKey();  // the inner server's guest token
  wsg.closeAll();
  secure::endGuestSessions(false);  // anyone from an older daily code too; saved links keep theirs
  touchState();
}
static void guestTick(uint32_t now) {
  static uint32_t last = 0;
  if (now - last < 30000) return;
  last = now;
  time_t t = time(nullptr);
  for (auto& id : guestlinks::pruneExpired(t > 1700000000 ? (uint32_t)t : 0)) {
    log_i("guest: %s ran out", id.c_str());
    secure::endLinkSessions(id);
  }
}

// Profiles a command speaks for ("p1,p2"): their own scenes and moods are usable and editable.
static std::vector<std::string> profileList(const char* csv) {
  std::vector<std::string> out;
  std::string cur;
  for (const char* p = csv ? csv : ""; ; p++) {
    if (*p == ',' || !*p) {
      if (shantyman::validProfileId(cur)) out.push_back(cur);
      cur.clear();
      if (!*p) break;
    } else cur += *p;
  }
  return out;
}

// Why a set of light zones can't be wired as asked ("" if it can): a pin something else uses, one
// pin given to two different jobs, or more data lines than there are.
static String layoutProblem(const AmbientLight* z) {
  int8_t lines[AMB_COUNT];
  int nl = 0;
  auto label = [](const AmbientLight& L) { return String(L.name[0] ? L.name : "a light zone"); };
  for (int a = 0; a < AMB_COUNT; a++) {
    const AmbientLight& L = z[a];
    if (!L.used) continue;
    int p = L.out == AmbOut::Lamp ? L.pin : (L.dataPin == PIN_LED_DATA ? -1 : L.dataPin);
    if (L.out == AmbOut::Lamp && p < 0) return "Enter the pin for " + label(L) + ".";
    if (p < 0) continue;
    if (inputs::pinBusy(p)) return "Pin " + String(p) + " is already used by the radio or a control; pick another for " + label(L) + ".";
    for (int b = 0; b < a; b++) {
      const AmbientLight& O = z[b];
      if (!O.used) continue;
      int q = O.out == AmbOut::Lamp ? O.pin : (O.dataPin == PIN_LED_DATA ? -1 : O.dataPin);
      // Strips may share a data pin (they chain); anything else on one pin can't work.
      if (q == p && (L.out == AmbOut::Lamp || O.out == AmbOut::Lamp)) return label(L) + " and " + label(O) + " can't share pin " + String(p) + ".";
    }
    if (L.out == AmbOut::Strip) {
      bool seen = false;
      for (int i = 0; i < nl; i++) seen |= lines[i] == p;
      if (!seen) lines[nl++] = p;
    }
  }
  if (nl > shantyman::LED_CHAINS - 1) return String("Strips can use ") + (shantyman::LED_CHAINS - 1) + " data pins besides the main one.";
  return "";
}

static void handleCommand(const char* text, shantyman::Role role = shantyman::Role::Admin, const char* profilesCsv = "") {
  const std::vector<std::string> mine = profileList(profilesCsv);
  const bool admin = role == shantyman::Role::Admin;
  // Saving, sharing, renaming or removing a scene or mode: every screen hears whether it worked
  // (and why not: a name already in use, someone else's…), so the one that asked can say.
  auto report = [](const char* what, bool ok, const String& err, const String& id) {
    JsonDocument r;
    r["type"] = "saved";
    r["what"] = what;
    r["ok"] = ok;
    if (!ok) r["error"] = err;
    if (id.length()) r["id"] = id;
    String js;
    serializeJson(r, js);
    ws.textAll(js);
    secure::broadcastMusic(js.c_str());
  };
  JsonDocument d;
  if (deserializeJson(d, text)) return;
  const char* c = d["cmd"] | "";
  bool guest = role == shantyman::Role::Guest;
  if (guest && !state.guestOn) return;
  // The loudest these controls may set: guests' limit, a limited profile's own, or anything.
  int limit = 60;
  if (role == shantyman::Role::Limited && !mine.empty()) accounts::profileLimited(mine[0], &limit);
  const int maxVol = guest ? state.guestMaxVol : role == shantyman::Role::Limited ? limit : 100;
  if (!shantyman::commandAllowed(role, c)) {
    log_w("web: '%s' isn't allowed for a %s screen: ignored", c, shantyman::roleName(role));
    return;
  }
  // Someone's using the radio: one powered up for a weather alert stays on. Picking anything else
  // ends the weather radio stream.
  if (strcmp(c, "wxSilence")) wxalerts::userActed();
  if (!strcmp(c, "source") || !strcmp(c, "tune") || !strcmp(c, "step") || !strcmp(c, "next") || !strcmp(c, "playInternet") ||
      !strcmp(c, "mood") || (!strcmp(c, "power") && !(d["on"] | false)))
    wxalerts::streamStopped();
  // Saving the radio's version (not the profile's own): admins asking for it, or no profiles at all.
  const bool forEveryone = mine.empty() || (admin && (d["everyone"] | false));
  if (!strcmp(c, "power")) {
    cmd::setPower(d["on"] | false);
    if (state.power && state.volume > maxVol) {  // it comes back at the last volume: not past the limit
      announce::Quiet q;
      cmd::setVolume(maxVol);
    }
  }
  else if (!strcmp(c, "volume")) {
    int v = d["value"] | state.volume;
    if (v > maxVol) v = max(maxVol, min(v, (int)state.volume));  // no higher than the limit (or where it already is)
    cmd::setVolume(v);
  }
  else if (!strcmp(c, "mute")) cmd::setMute(d["on"] | !state.muted);
  else if (!strcmp(c, "source")) {
    Source s;
    Band b;
    const char* name = d["name"] | "";
    if (shantyman::bandFromName(name, b)) {
      if (!state.power) cmd::setPower(true);
      radio::selectBand(b);
    } else if (sourceFromName(name, s)) {
      cmd::selectSource(s);
    }
  } else if (!strcmp(c, "tune")) radio::tuneTo(d["khz"] | state.currentKhz());
  else if (!strcmp(c, "step")) radio::tuneBy(d["dir"] | 1);
  else if (!strcmp(c, "next")) {
    if (state.source == Source::Phono) {}  // a record has no stations or tracks to step through
    else if (state.source == Source::Internet) radio::stepInternet(d["dir"] | 1, true);
    else radio::nextStation(d["dir"] | 1);
  } else if (!strcmp(c, "playInternet")) radio::playInternet(d["i"] | 0);
  else if (!strcmp(c, "favorite")) radio::toggleFavorite();
  else if (!strcmp(c, "favoriteN")) {  // from voice: favorite n of a profile (AM, FM then SW, each as the profile lists them)
    std::string prof = (const char*)(d["profile"] | "");
    int n = d["n"] | 0;
    if (shantyman::validProfileId(prof) && n > 0) {
      int i = 0;
      for (int b = 0; b < shantyman::BAND_COUNT; b++) {
        bool done = false;
        for (uint32_t khz : accounts::favorites(prof, shantyman::bandInfo((shantyman::Band)b).name))
          if (++i == n) {
            if (!state.power) cmd::setPower(true);
            radio::selectBand((shantyman::Band)b);
            radio::tuneTo(khz);
            done = true;
            break;
          }
        if (done) break;
      }
    }
  }
  else if (!strcmp(c, "favRemove")) radio::removeFavorite(d["khz"] | 0);
  else if (!strcmp(c, "treble")) cmd::setTreble(d["value"] | 0);
  else if (!strcmp(c, "bass")) cmd::setBass(d["value"] | 0);
  else if (!strcmp(c, "sub")) cmd::setSub(d["on"] | true);
  else if (!strcmp(c, "profile")) cmd::selectProfile(d["index"] | 0, mine.empty() ? String() : String(mine[0].c_str()));
  else if (!strcmp(c, "profileDefault")) {  // members: {index}, the profile chosen when the selected one is tapped
    int i = d["index"] | -1;
    if (i >= 0 && i < (int)profiles.size()) {
      if (forEveryone) state.profileDefault = profiles[i].name;
      else ovr::setDefault(mine[0].c_str(), "soundDefault", profiles[i].name);
      touchState();
    }
  }
  else if (!strcmp(c, "saveProfile")) cmd::saveProfile(forEveryone ? String() : String(mine[0].c_str()));
  else if (!strcmp(c, "pair")) cmd::startPairing();
  else if (!strcmp(c, "cancelPair")) cmd::cancelPairing();
  else if (!strcmp(c, "playPause")) {
    cmd::playPause();
  } else if (!strcmp(c, "musicWanted")) {
    musicWantedAt = millis();  // a display wants visualizer frames for the next 6 s
  } else if (!strcmp(c, "seek")) {
    if (state.source != Source::Phono && state.source != Source::Radio) net::post(net::JobType::Seek, "", d["sec"] | 0);
  } else if (!strcmp(c, "track")) {
    if (state.source == Source::Phono) {}  // nothing to skip on a record
    else if (state.source == Source::Internet && !radio::table().internet.empty()) radio::stepInternet(d["dir"] | 1, true);
    else cmd::trackSkip(d["dir"] | 1);
  }
  else if (!strcmp(c, "sleep")) {
    cmd::setSleep(d["minutes"] | 0);
    announce::sleepSet(d["minutes"] | 0);
  }
  // Dial calibration
  else if (!strcmp(c, "jog")) dial::jog(d["steps"] | 0);
  else if (!strcmp(c, "home")) dial::home();
  else if (!strcmp(c, "calAdd")) dial::addCalPoint(state.band, d["khz"] | state.currentKhz());
  else if (!strcmp(c, "calClear")) dial::clearCal(state.band);
  else if (!strcmp(c, "calSave")) dial::saveCalibration();
  else if (!strcmp(c, "calBand")) {
    Band b;
    if (shantyman::bandFromName(d["band"] | "", b)) state.band = b;  // pick band without playing
  }
  // Settings
  else if (!strcmp(c, "setWiim")) {
    String host = d["host"] | "";
    host.trim();
    netcfg::setWiimHost(host);  // empty = find it automatically
    if (!host.isEmpty()) net::setHost(host.c_str());
    else net::post(net::JobType::AmpFind);
  } else if (!strcmp(c, "ampFind")) {
    bool queued = net::post(net::JobType::AmpFind);
    log_event("WiiM search (Settings): asked for%s", queued ? "" : ", but the network queue is full");
  }
  else if (!strcmp(c, "setHostName")) {
    // New name on the network: mDNS answers to it right away; the router learns it on the next reconnect.
    if (netcfg::setHostName(d["name"] | "")) {
      netcfg::startMdns();
      secure::reloadCertificate();  // a self-signed certificate names <name>.local
    }
    touchState(false);
  } else if (!strcmp(c, "setSubnets")) {
    String list = d["list"] | "";
    std::vector<shantyman::Subnet> chk;
    if (shantyman::parseSubnets(list.c_str(), chk)) netcfg::setWiimSubnets(list);
    touchState(false);
  } else if (!strcmp(c, "setZip")) {
    // Fixed location by ZIP code; an empty one goes back to automatic.
    String z = d["zip"] | "";
    z.trim();
    if (z.length() <= 10) {
      local::setZip(z);
      touchState();
    }
  } else if (!strcmp(c, "setLocation")) {
    // Fixed location by coordinates: {lat, lon, from: "phone"|"coords"} ("Use my location"
    // sends the phone's, or typed in by hand).
    if (local::setCoords(d["lat"] | 0.0, d["lon"] | 0.0, d["from"] | "coords")) touchState();
  } else if (!strcmp(c, "localRange")) {
    local::setRange(d["km"] | 120);  // members and admins (not guests)
  } else if (!strcmp(c, "prefetchPlace")) {
    // A favourite was saved (or a screen lists its favourites): look its stations up ahead of time.
    local::prefetch(d["lat"] | 0.0, d["lon"] | 0.0, d["label"] | "", d["cc"] | "");
  } else if (!strcmp(c, "setPlace")) {
    // The content location, from any screen (guests too): {lat, lon, label, cc}, or {follow:true}
    // to go back to the radio's own location. Only what's offered changes; the radio's own
    // location (clock, schedules) stays the admin's.
    if (d["follow"] | false) local::clearHere();
    else local::setHere(d["lat"] | 0.0, d["lon"] | 0.0, d["label"] | "", d["cc"] | "");
    touchState();
  } else if (!strcmp(c, "locationAuto")) {
    local::setAutoLocation();  // estimate from the internet connection again
    touchState();
  } else if (!strcmp(c, "balance")) cmd::setBalance(d["value"] | 0);
  else if (!strcmp(c, "channelMode")) cmd::setChannelMode(d["value"] | 0);
  else if (!strcmp(c, "subCross")) cmd::setSubCrossover(d["value"] | 80);
  else if (!strcmp(c, "subPhase")) cmd::setSubPhase((d["value"] | 0) == 180);
  else if (!strcmp(c, "subDelay")) cmd::setSubDelay(d["value"] | 0);
  else if (!strcmp(c, "bassMains")) cmd::setBassToMains(d["on"] | false);
  else if (!strcmp(c, "roomOutput")) cmd::setRoomOutput(d["on"] | false);
  else if (!strcmp(c, "fixedVolume")) cmd::setFixedVolume(d["on"] | false);
  else if (!strcmp(c, "tvInput")) cmd::setTvInput(d["value"] | 0);
  else if (!strcmp(c, "hasPhono")) cmd::setHasPhono(d["on"] | true);
  else if (!strcmp(c, "hasSub")) cmd::setHasSub(d["on"] | true);
  else if (!strcmp(c, "checkUsb")) library::checkUsb(false);
  else if (!strcmp(c, "castConfig")) cmd::setCastWake(d["wake"] | state.castWake, d["offMin"] | 0);  // admins
  else if (!strcmp(c, "wiimName")) {  // admins: what Google Home and Alexa call the WiiM as a speaker
    String n = d["name"] | "", enc;
    n.trim();
    if (n.length() && n.length() <= 40) {
      for (unsigned char ch : n) {
        if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.') enc += (char)ch;
        else { char h[4]; snprintf(h, sizeof h, "%%%02X", ch); enc += h; }
      }
      net::post(net::JobType::Raw, ("setDeviceName:" + enc).c_str());  // VERIFY on the bench
      state.wiimName = n;
      touchState();
    }
  }
  else if (!strcmp(c, "roomScan")) net::post(net::JobType::RoomScan);
  else if (!strcmp(c, "presetScan")) net::post(net::JobType::PresetScan);
  else if (!strcmp(c, "guest")) {
    if (d["on"].is<bool>()) state.guestOn = d["on"];
    if (d["open"].is<bool>()) state.guestOpen = d["open"];
    if (d["maxVol"].is<int>()) state.guestMaxVol = constrain((int)d["maxVol"], 5, 100);
    if (d["hours"].is<int>()) state.guestHours = constrain((int)d["hours"], 0, 168);  // admins only; 0 = permanent
    if (!state.guestOn) {
      wsg.closeAll();
      secure::endGuestSessions(true);  // every guest, named links too
    }
    touchState();
  } else if (!strcmp(c, "guestNewKey")) {
    signOutGuests();
  }
  else if (!strcmp(c, "volStep")) {
    state.volStep = constrain((int)(d["step"] | 1), 1, 10);
    touchState();
  } else if (!strcmp(c, "announce")) {
    state.announce = d["on"] | false;
    touchState();
  } else if (!strcmp(c, "announcePower")) {
    state.announceOnPower = d["on"] | false;
    touchState();
  } else if (!strcmp(c, "announceEvents")) {
    state.announceEvents = d["on"] | false;
    touchState();
  } else if (!strcmp(c, "announceVol")) {
    state.announceVol = constrain((int)(d["vol"] | 35), 0, 100);
    touchState();
  } else if (!strcmp(c, "announceVoice")) {
    const char* v = d["voice"] | "";
    if (announce::validVoice(v)) { state.announceVoice = v; touchState(); }
  } else if (!strcmp(c, "announceTest")) {
    if (state.power) announce::preview(d["id"] | "");
  } else if (!strcmp(c, "controlsReset")) panel::reset();
  else if (!strcmp(c, "touch")) panel::touch(d["i"] | -1, d["hold"] | false);  // a touchscreen button on the display
  else if (!strcmp(c, "knobZero")) knobs::zero(d["i"] | -1);
  else if (!strcmp(c, "roomJoin") || !strcmp(c, "roomLeave")) {
    IPAddress ip;  // only plain LAN IPs go into the command
    if (ip.fromString((const char*)(d["ip"] | "")))
      net::post(!strcmp(c, "roomJoin") ? net::JobType::RoomJoin : net::JobType::RoomLeave, ip.toString().c_str());
  } else if (!strcmp(c, "test")) selftest::command(d.as<JsonVariantConst>());
  else if (!strcmp(c, "streamsNow")) {
    Band b;
    const char* bn = d["band"] | "";
    streams::checkNow(!strcmp(bn, "INTERNET") ? streams::INTERNET : shantyman::bandFromName(bn, b) ? static_cast<int>(b) : -1);
  }
  else if (!strcmp(c, "streamsAuto")) streams::setAuto(d["on"] | true);
  else if (!strcmp(c, "fwCheck")) fwupdate::checkNow();
  else if (!strcmp(c, "fwInstall")) fwupdate::install();
  else if (!strcmp(c, "fwAuto")) fwupdate::setAuto(d["on"] | true);
  else if (!strcmp(c, "fwChannel")) fwupdate::setChannel(!strcmp(d["channel"] | "", "dev"));
  // Downloads (extra voices) and the SD card
  else if (!strcmp(c, "dlRefresh")) downloads::refresh();
  else if (!strcmp(c, "dlInstall")) downloads::install(d["id"] | "");
  else if (!strcmp(c, "dlRemove")) {
    const char* id = d["id"] | "";
    if (downloads::remove(id) && state.announceVoice == id) {  // the voice in use: back to the default
      state.announceVoice = announce::defaultVoice();
      touchState();
    }
  }
  else if (!strcmp(c, "dlCancel")) downloads::cancel();
  else if (!strcmp(c, "dlLibrary")) downloads::setLibrary(d["url"] | "");
  else if (!strcmp(c, "sdCheck")) storage::cardCheck();
  else if (!strcmp(c, "sdEject")) storage::cardEject();
  else if (!strcmp(c, "sdFormat")) storage::cardFormat();
  else if (!strcmp(c, "haConfig")) ha::configure(d);
  else if (!strcmp(c, "haLinks")) halinks::configure(d);  // {url, token} or {clear: true}
  else if (!strcmp(c, "haDevices")) halinks::listDevices();  // answers {"type":"haDevices"}
  else if (!strcmp(c, "haTest")) halinks::test();
  else if (!strcmp(c, "alertDismiss")) {
    if (!strcmp(d["id"] | "", "rollback")) rollback::clearNotice();
    if (!strcmp(d["id"] | "", "ip")) netcfg::clearIpNotice();
    if (!strcmp(d["id"] | "", "settings")) settings::clearNotice();
    fwupdate::clearError();
    touchState(false);
  }
  else if (!strcmp(c, "setTz")) {
    String tz = d["tz"] | "", name = d["name"] | "";
    if (tz.length() > 0 && tz.length() < 64 && name.length() < 48) {
      state.tz = tz;
      state.tzName = name.isEmpty() ? tz : name;
      wake::applyTimeZone();
      touchState();
    }
  } else if (!strcmp(c, "setAlarm")) {
    if (d["on"].is<bool>()) state.alarmOn = d["on"];
    if (d["minute"].is<int>()) state.alarmMinute = constrain((int)d["minute"], 0, 1439);
    if (d["days"].is<int>()) state.alarmDays = (int)d["days"] & 0x7F;
    Band b;
    if (shantyman::bandFromName(d["band"] | "", b)) state.alarmBand = static_cast<uint8_t>(b);
    if (d["khz"].is<uint32_t>()) {
      uint32_t k = d["khz"];
      state.alarmKhz = k ? shantyman::clampToBand(static_cast<Band>(state.alarmBand), k) : 0;
    }
    if (d["volume"].is<int>()) state.alarmVolume = constrain((int)d["volume"], 1, 100);
    if (d["ramp"].is<int>()) state.alarmRampSec = constrain((int)d["ramp"], 0, 600);
    touchState();
  } else if (!strcmp(c, "skedNow")) sked::updateNow();
  else if (!strcmp(c, "skedAuto")) sked::setAuto(d["on"] | true);
  else if (!strcmp(c, "localNow")) local::updateNow();
  else if (!strcmp(c, "localAuto")) local::setAuto(d["on"] | true);
  else if (!strcmp(c, "wifiReset")) pendingWifiReset = true;
  else if (!strcmp(c, "wifi6")) netlink::setWifi6(d["on"] | false);
  else if (!strcmp(c, "apPref")) netlink::setPreferredAp(d["id"] | "");
  else if (!strcmp(c, "wifiScan")) netlink::findNetworks();
  else if (!strcmp(c, "findMe")) netcfg::setFindMe(d["on"] | true);
  else if (!strcmp(c, "wifiJoin")) netlink::joinNetwork(String(d["ssid"] | ""), String(d["pass"] | ""));
  else if (!strcmp(c, "tunerScan")) {  // {band}: look for stations the receiver picks up
    shantyman::Band b;
    if (tuner::fitted() && shantyman::bandFromName(d["band"] | "", b)) radio::scan(b);
    touchState(false);
  }
  else if (!strcmp(c, "tunerScanStop")) { tuner::stopScan(); touchState(false); }
  else if (!strcmp(c, "tunerBands")) {  // {bands: bit per band (AM 1, SW 2, FM 4) played over the air}
    state.tunerBands = (uint8_t)(d["bands"] | (int)state.tunerBands) & 0x07;
    touchState();
  }
  else if (!strcmp(c, "irLearn")) {  // {on}: report the next remote button pressed ({type: irCode, code})
    if (!ir::fitted()) broadcast("{\"type\":\"irLearnEnd\",\"error\":\"No IR receiver is set up: enter its pin and save first.\"}");
    else ir::learn(d["on"] | true);
  }
  else if (!strcmp(c, "ledLayout")) {
    // {sw, am, drawer, rev, zones?: [{id?, name, leds, rev, out: strip|lamp, pin, dataPin, rgb}]}:
    // the dial and drawer LED counts, and (if given) the whole list of light zones, in order along
    // the strip. A zone with an id keeps it (and its scenes); a new one takes a free id. A strip
    // with a dataPin is on its own data line (zones on one pin chain in list order). Every screen
    // hears {type: layoutSaved, ok, error}.
    int sw = d["sw"] | (int)state.ledSw, am = d["am"] | (int)state.ledAm, dr = d["drawer"] | (int)state.ledDrawer;
    AmbientLight next[AMB_COUNT];
    for (int a = 0; a < AMB_COUNT; a++) next[a] = state.amb[a];
    bool zonesGiven = d["zones"].is<JsonArrayConst>(), ok = sw >= 0 && am >= 0 && dr >= 0 && sw <= LED_MAX && am <= LED_MAX && dr <= LED_MAX;
    if (zonesGiven) {
      bool keep[AMB_COUNT] = {};
      JsonArrayConst zs = d["zones"];
      for (JsonObjectConst z : zs) { int a = ambFromName(z["id"] | ""); if (a >= 0) keep[a] = true; }
      for (int a = 0; a < AMB_COUNT; a++) if (!keep[a]) next[a].used = false;
      for (JsonObjectConst z : zs) {
        int a = ambFromName(z["id"] | "");
        if (a < 0) for (int k = 0; k < AMB_COUNT && a < 0; k++) if (!next[k].used && !keep[k]) { a = k; keep[k] = true; next[k] = AmbientLight(); }
        if (a < 0) { ok = false; break; }  // more than 8
        next[a].fromSetup(z);
      }
    }
    int total = sw + am + dr;
    for (int a = 0; a < AMB_COUNT; a++) total += next[a].used && next[a].out == AmbOut::Strip ? next[a].leds : 0;
    String why = layoutProblem(next);
    if (!ok) why = "Eight light zones at most.";
    else if (total > LED_MAX) why = String(LED_MAX) + " LEDs at most in all.";
    ok = ok && why.isEmpty();
    {
      JsonDocument r;
      r["type"] = "layoutSaved";
      r["ok"] = ok;
      if (!ok) r["error"] = why;
      String js;
      serializeJson(r, js);
      ws.textAll(js);
      secure::broadcastMusic(js.c_str());
    }
    if (ok) {
      state.ledSw = sw;
      state.ledAm = am;
      state.ledDrawer = dr;
      state.ledRev = (d["rev"] | (int)state.ledRev) & 0x07;
      for (int a = 0; a < AMB_COUNT; a++) state.amb[a] = next[a];
      lights::applyLayout();
      touchState();
    }
  } else if (!strcmp(c, "lightScene")) {  // {id}: a lighting scene these profiles can see
    scenes::applyId(d["id"] | "", mine);
  } else if (!strcmp(c, "lightSceneDefault")) {  // members: {id}, the look chosen when the selected one is tapped
    String err;
    report("scene", scenes::setDefault(d["id"] | "", err, forEveryone ? String() : String(mine[0].c_str())), err, d["id"] | "");
  } else if (!strcmp(c, "lightSceneSave")) {  // {name, id?, shared}: the current look (a new scene, or over one)
    String err, id = scenes::save(d["name"] | "", d["id"] | "", mine, d["shared"] | false, admin, err, d["everyone"] | false);
    report("scene", id.length() > 0, err, id);
  } else if (!strcmp(c, "lightSceneRename")) {
    String err;
    report("scene", scenes::rename(d["id"] | "", d["name"] | "", mine, admin, err), err, d["id"] | "");
  } else if (!strcmp(c, "lightSceneShare")) {
    String err;
    report("scene", scenes::setShared(d["id"] | "", d["shared"] | false, mine, admin, err), err, d["id"] | "");
  } else if (!strcmp(c, "lightSceneDelete")) {
    String err;
    report("scene", scenes::removeId(d["id"] | "", mine, admin, err), err, "");
  } else if (!strcmp(c, "lightScenesReset")) scenes::reset();
  else if (!strcmp(c, "wxSilence")) wxalerts::silence();   // anyone, guests too
  else if (!strcmp(c, "weatherRadio")) wxalerts::playStream();
  else if (!strcmp(c, "wxTest")) wxalerts::test();          // admins
  else if (!strcmp(c, "wxConfig")) {                         // admins: {cfg: {…}}
    String err;
    report("wx", wxalerts::setConfig(d["cfg"], err), err, "");
  } else if (!strcmp(c, "outageLight")) {                    // anyone, in a power cut: {on?} (none: the other way)
    outage::setLight(d["on"].is<bool>() ? (d["on"].as<bool>() ? 1 : 0) : -1);
  } else if (!strcmp(c, "mainsConfig")) {                    // admins: {cfg: {…}}
    String err;
    report("mains", outage::setConfig(d["cfg"], err), err, "");
  } else if (!strcmp(c, "ovrReset")) {  // members: {kind: mood|scene|sound|default, id, field?}, their own version back to the radio's
    if (!mine.empty() && ovr::reset(mine[0].c_str(), d["kind"] | "", d["id"] | "", d["field"] | "")) touchState(false);
  } else if (!strcmp(c, "mood")) {  // {id}: anyone who can see it, guests too (their volume stays within the guest limit)
    moods::applyId(d["id"] | "", mine, maxVol);
  } else if (!strcmp(c, "endMood")) {  // the mood on now ends: lights back to how they were
    moods::end();
  } else if (!strcmp(c, "moodSave")) {  // members: {mood: {id?, name, scene, music, value, profile, volume, sleep, shared}}
    if (role == shantyman::Role::Limited) d["mood"]["shared"] = false;  // a limited profile's own stay its own
    String err, id = moods::save(d["mood"], mine, admin, err);
    report("mood", id.length() > 0, err, id);
  } else if (!strcmp(c, "moodShare")) {
    String err;
    report("mood", moods::setShared(d["id"] | "", d["shared"] | false, mine, admin, err), err, d["id"] | "");
  } else if (!strcmp(c, "moodDelete")) {
    String err;
    report("mood", moods::removeId(d["id"] | "", mine, admin, err), err, "");
  } else if (!strcmp(c, "moodsReset")) moods::reset();
  else if (!strcmp(c, "lightColor")) {
    // Voice: {zone: "dial"|"drawer"|"back"|"floor", hex: "#rrggbb"} or {zone, kelvin: 2700}. The
    // dial color is set for every mode with the radio on (so it stays when the source changes);
    // the drawer's for every mode; the back-wall and floor glows have one color each.
    uint32_t col = 0;
    bool ok = d["kelvin"].is<int>() ? (col = shantyman::kelvinToRgbw(d["kelvin"]), true) : shantyman::rgbHexToRgbw(d["hex"] | "", col);
    int amb = ambFromName(d["zone"] | "dial");
    if (ok && amb >= 0) {
      AmbientLight& L = state.amb[amb];
      L.color = col;
      L.on = true;
      if (shantyman::lightFxIsMusic((shantyman::LightFx)L.fx) || L.fx == (uint8_t)shantyman::LightFx::Rainbow)
        L.fx = 0;  // a color asked for by name should show as that color
      scenes::changed();
      touchState();
    } else if (ok) {
      bool drawer = !strcmp(d["zone"] | "dial", "drawer");
      if (drawer) for (int m = 0; m < 7; m++) state.ledColor[m][1] = col;
      else if (!state.power) state.ledColor[6][0] = col;  // the off look's dial
      else for (int m = 0; m < 6; m++) state.ledColor[m][0] = col;
      if (!drawer && state.brightness == 0) state.brightness = 180;
      if (drawer) state.drawerLight = true;
      scenes::changed();
      touchState();
    }
  } else if (!strcmp(c, "lightFx")) {
    // Voice: {fx: "flicker"} for the dial in every mode with the radio on, or with it off its off look.
    shantyman::LightFx f;
    if (shantyman::lightFxFromName(d["fx"] | "", f)) {
      for (int m = state.power ? 0 : 6; m < (state.power ? 6 : 7); m++) state.ledFx[m] = (uint8_t)f;
      scenes::changed();
      touchState();
    }
  } else if (!strcmp(c, "ledColor")) {
    // {mode: 0..6, dial: 0xRRGGBBWW, cabinet: 0xRRGGBBWW}; either color may be left out.
    int m = d["mode"] | -1;
    scenes::changed();
    if (m >= 0 && m < 7) {
      if (d["dial"].is<uint32_t>()) state.ledColor[m][0] = d["dial"].as<uint32_t>();
      if (d["cabinet"].is<uint32_t>()) state.ledColor[m][1] = d["cabinet"].as<uint32_t>();
      touchState();
    }
  } else if (!strcmp(c, "ledFx")) {
    // {mode: 0..6, fx: "breathe" etc., amount: 0..100}; either may be left out.
    int m = d["mode"] | -1;
    scenes::changed();
    shantyman::LightFx f;
    if (m >= 0 && m < 7) {
      if (shantyman::lightFxFromName(d["fx"] | "", f)) state.ledFx[m] = (uint8_t)f;
      if (d["amount"].is<int>()) state.ledFxAmt[m] = constrain((int)d["amount"], 0, 100);
      if (d["speed"].is<int>()) state.ledFxSpeed[m] = constrain((int)d["speed"], 0, 100);
      touchState();
    }
  } else if (!strcmp(c, "ledColorsReset")) {
    scenes::changed();
    memcpy(state.ledColor, LED_COLOR_DEFAULTS, sizeof(state.ledColor));
    memset(state.ledFx, 0, sizeof(state.ledFx));
    memset(state.ledFxAmt, 60, sizeof(state.ledFxAmt));
    memset(state.ledFxSpeed, 50, sizeof(state.ledFxSpeed));
    touchState();
  } else if (!strcmp(c, "zoneLight") || !strcmp(c, "zoneBright") || !strcmp(c, "zoneLook") ||
             !strcmp(c, "backLight") || !strcmp(c, "backBright") || !strcmp(c, "backLook") ||
             !strcmp(c, "floorLight") || !strcmp(c, "floorBright") || !strcmp(c, "floorLook")) {
    // A light zone {zone: id}: zoneLight {on} (in the look showing; old apps' {always} sets it on in the off look),
    // zoneBright {value}, and from the app zoneLook {color: 0xRRGGBBWW, fx: "breathe", amount,
    // speed}, any of which may be left out. backLight… / floorLight… are the same for those two.
    int a = c[0] == 'z' ? ambFromName(d["zone"] | "") : c[0] == 'f' ? AMB_FLOOR : AMB_BACK;
    if (a < 0) return;
    const char* what = c + (c[0] == 'f' ? 5 : 4);
    AmbientLight& L = state.amb[a];
    shantyman::LightFx f;
    if (!strcmp(what, "Light")) {
      if (d["on"].is<bool>()) L.on = d["on"];
      if (d["always"].is<bool>()) (state.power ? state.otherLook.amb[a].on : L.on) = d["always"];
    } else if (!strcmp(what, "Bright")) {
      L.bright = constrain((int)(d["value"] | 120), 5, 255);
    } else {
      if (d["color"].is<uint32_t>()) L.color = d["color"].as<uint32_t>();
      if (shantyman::lightFxFromName(d["fx"] | "", f)) L.fx = (uint8_t)f;
      if (d["amount"].is<int>()) L.amt = constrain((int)d["amount"], 0, 100);
      if (d["speed"].is<int>()) L.spd = constrain((int)d["speed"], 0, 100);
    }
    scenes::changed();
    touchState();
  } else if (!strcmp(c, "drawerLight")) {
    scenes::changed();
    state.drawerLight = d["on"] | true;
    touchState();
  } else if (!strcmp(c, "drawerBright")) {
    scenes::changed();
    state.drawerBright = constrain((int)(d["value"] | 160), 10, 255);
    touchState();
  } else if (!strcmp(c, "brightness")) {
    scenes::changed();
    state.brightness = constrain((int)(d["value"] | 180), 0, 255);  // 0 = dial lights off (voice: "turn off the dial lights")
    // With the radio off, a dial with no "Radio off" color would stay dark: give it warm white.
    if (!state.power && state.brightness && state.ledColor[6][0] == 0)
      state.ledColor[6][0] = 0x000000FF;
    touchState();
  }
  touchState(false);  // always echo the resulting state
}

static void onWsEvent(AsyncWebSocket*, AsyncWebSocketClient* client, AwsEventType type, void* arg,
                      uint8_t* data, size_t len) {
  if (type == WS_EVT_CONNECT) {
    touchState(false);  // new client gets a full state push
  } else if (type == WS_EVT_DATA) {
    AwsFrameInfo* info = (AwsFrameInfo*)arg;
    if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT &&
        len < sizeof(WebCmd::json)) {
      WebCmd c{};
      memcpy(c.json, data, len);
      c.json[len] = 0;
      c.role = (uint8_t)shantyman::Role::Admin;  // the password-protected socket
      xQueueSend(cmdQueue, &c, 0);
    }
  }
}

static void onGuestEvent(AsyncWebSocket*, AsyncWebSocketClient* client, AwsEventType type, void* arg,
                         uint8_t* data, size_t len) {
  if (type == WS_EVT_CONNECT) {
    if (!state.guestOn) { client->close(); return; }
    touchState(false);
  } else if (type == WS_EVT_DATA) {
    AwsFrameInfo* info = (AwsFrameInfo*)arg;
    if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT && len < sizeof(WebCmd::json)) {
      WebCmd c{};
      memcpy(c.json, data, len);
      c.json[len] = 0;
      c.role = (uint8_t)shantyman::Role::Guest;
      xQueueSend(cmdQueue, &c, 0);
    }
  }
}

// The backup file: every setting and file settings_registry.h has as Backup, as it is (format 2;
// docs/SETTINGS.md). It holds password hashes and keys: keep it private. "" if it couldn't be made
// whole for lack of memory: no backup, rather than one with something missing.
static String backupJson() {
  JsonDocument d;
  d["app"] = "shantyman-radio";
  d["format"] = 2;
  d["firmware"] = FW_VERSION;
  d["created"] = (uint32_t)time(nullptr);
  if (!settings::exportJson(d.as<JsonObject>()) || d.overflowed()) return "";
  size_t want = measureJson(d);
  String out;
  serializeJson(d, out);
  return out.length() == want ? out : String();  // a String that ran out of memory comes up short
}

static bool writeJson(const char* path, JsonVariantConst v) {
  return settings::saveJson(path, v);  // settings: callers of writeJson()
}

// A backup file from before format 2, applied field by field.
static bool applyRestoreV1(JsonDocument& d) {
  bool ok = true;
  if (d["stations"].is<JsonObject>()) {
    String st;
    serializeJson(d["stations"], st);
    ok &= radio::saveStations(st);
  }
  if (d["calibration"].is<JsonObject>()) {
    ok &= writeJson("/calibration.json", d["calibration"]);
    dial::loadCalibration();
  }
  if (d["profiles"].is<JsonObject>()) {
    ok &= writeJson("/profiles.json", d["profiles"]);
    profilesLoad();
    if (state.profile >= profiles.size()) state.profile = 0;
  }
  if (d["controls"].is<JsonObject>()) ok &= panel::fromJson(d["controls"].as<JsonVariantConst>());
  JsonObject st = d["settings"];
  if (!st.isNull()) {
    if (st["zip"].is<const char*>()) state.zip = (const char*)st["zip"];
    if (d["location"].is<JsonObjectConst>()) local::fromJson(d["location"]);
    else if (state.zip.length()) local::setZip(state.zip);  // older backups: the ZIP code
    if (st["brightness"].is<int>()) state.brightness = constrain((int)st["brightness"], 10, 255);
    if (st["drawerLight"].is<bool>()) state.drawerLight = st["drawerLight"];
    for (int m = 0; m < 7; m++) {
      shantyman::LightFx f;
      if (shantyman::lightFxFromName(st["ledFx"][m] | "", f)) state.ledFx[m] = (uint8_t)f;
      if (st["ledFxAmt"][m].is<int>()) state.ledFxAmt[m] = constrain((int)st["ledFxAmt"][m], 0, 100);
      if (st["ledFxSpeed"][m].is<int>()) state.ledFxSpeed[m] = constrain((int)st["ledFxSpeed"][m], 0, 100);
    }
    if (st["ledColor"].is<JsonArrayConst>() && st["ledColor"].size() == 7)
      for (int m = 0; m < 7; m++)
        for (int k = 0; k < 2; k++) state.ledColor[m][k] = st["ledColor"][m][k] | state.ledColor[m][k];
    if (st["drawerBright"].is<int>()) state.drawerBright = constrain((int)st["drawerBright"], 10, 255);
    auto count = [&](const char* k) { int v = st[k] | -1; return v >= 0 && v <= LED_MAX; };  // each one sane
    if (count("ledSw") && count("ledAm") && count("ledDrawer")) {
      AmbientLight next[AMB_COUNT];
      int total = (int)st["ledSw"] + (int)st["ledAm"] + (int)st["ledDrawer"];
      if (st["zones"].is<JsonArrayConst>()) {
        for (JsonObjectConst z : st["zones"].as<JsonArrayConst>()) {
          int a = ambFromName(z["id"] | "");
          if (a >= 0) next[a].fromSetup(z);
        }
      } else {  // a backup from before light zones: the back-wall and floor glows
        auto part = [&](const char* k) { return constrain((int)(st[k] | 0), 0, LED_MAX); };
        int back = part("ledBackL") + part("ledBack") + part("ledBackR"), floor = part("ledFloor");
        if (back) { next[AMB_BACK].used = true; next[AMB_BACK].leds = back; strcpy(next[AMB_BACK].name, "Back-wall glow"); }
        if (floor) { next[AMB_FLOOR].used = true; next[AMB_FLOOR].leds = floor; strcpy(next[AMB_FLOOR].name, "Floor glow"); }
      }
      for (auto& z : next) total += z.used && z.out == AmbOut::Strip ? z.leds : 0;
      if (total <= LED_MAX) {
        state.ledSw = st["ledSw"];
        state.ledAm = st["ledAm"];
        state.ledDrawer = st["ledDrawer"];
        state.ledRev = (st["ledRev"] | 0) & 0x07;
        for (int a = 0; a < AMB_COUNT; a++) { next[a].always = state.amb[a].always; state.amb[a] = next[a]; }
        lights::applyLayout();
      }
    }
    for (int a = 0; a < AMB_COUNT; a++)
      if (st[ambName(a)].is<JsonObjectConst>()) state.amb[a].fromJson(st[ambName(a)]);
    // Both looks (older backups have one: it replaces the look showing, the other stays). The
    // backup's looks are for its radio-on/off at the time; the one fitting the radio now shows.
    if (st["otherLook"].is<JsonObjectConst>()) {
      lookFromJson(st["otherLook"], state.otherLook);
      state.lookIsOn = st["lookIsOn"] | state.lookIsOn;
      lightsShowFor(state.power);
    }
    if (st["tz"].is<const char*>()) {
      state.tz = (const char*)st["tz"];
      state.tzName = (const char*)(st["tzName"] | st["tz"]);
      wake::applyTimeZone();
    }
    for (int b = 0; b < shantyman::BAND_COUNT; b++) {
      JsonArray a = st["favorites"][shantyman::BANDS[b].name];
      if (a.isNull()) continue;
      state.favorites[b].clear();
      for (uint32_t f : a)
        if (state.favorites[b].size() < 8) state.favorites[b].push_back(f);
    }
    JsonObject sp = st["speakers"];
    if (!sp.isNull()) {
      state.balance = constrain((int)(sp["balance"] | 0), -100, 100);
      state.channelMode = (sp["channelMode"] | 0) % 4;
      state.subCross = constrain((int)(sp["subCross"] | 80), 30, 250);
      state.subPhase180 = sp["subPhase180"] | false;
      state.subDelay = constrain((int)(sp["subDelay"] | 0), -200, 200);
      state.bassToMains = sp["bassToMains"] | false;
      state.roomOutput = sp["roomOutput"] | false;
      state.fixedVolume = sp["fixedVolume"] | false;
      state.tvInput = constrain((int)(sp["tvInput"] | 0), 0, 4);
      state.hasPhono = sp["hasPhono"] | true;
      state.hasSub = sp["hasSub"] | true;
      if (st["castWake"].is<bool>()) state.castWake = st["castWake"];
      if (st["castOffMin"].is<int>()) state.castOffMin = constrain((int)st["castOffMin"], 1, 240);
      if (st["profileDefault"].is<const char*>()) state.profileDefault = (const char*)st["profileDefault"];
      if (st["sceneDefault"].is<const char*>()) { String e; scenes::setDefault(st["sceneDefault"], e); }
      if (st["volStep"].is<int>()) state.volStep = constrain((int)st["volStep"], 1, 10);
      if (st["guestOn"].is<bool>()) state.guestOn = st["guestOn"];
      if (st["guestOpen"].is<bool>()) state.guestOpen = st["guestOpen"];
      if (st["guestMaxVol"].is<int>()) state.guestMaxVol = constrain((int)st["guestMaxVol"], 5, 100);
      if (st["guestHours"].is<int>()) state.guestHours = constrain((int)st["guestHours"], 0, 168);
      state.announce = st["announce"] | false;
      state.announceOnPower = st["announceOnPower"] | false;
      state.announceEvents = st["announceEvents"] | false;
      state.announceVol = constrain((int)(st["announceVol"] | 35), 0, 100);
      if (announce::validVoice(st["announceVoice"] | "")) state.announceVoice = (const char*)st["announceVoice"];
      cmd::applySpeakerSetup();
    }
    JsonObject al = st["alarm"];
    if (!al.isNull()) {
      state.alarmOn = al["on"] | false;
      state.alarmMinute = (al["minute"] | 420) % 1440;
      state.alarmDays = (al["days"] | 0x3E) & 0x7F;
      state.alarmBand = (al["band"] | 2) % shantyman::BAND_COUNT;
      state.alarmKhz = al["khz"] | 0;
      state.alarmVolume = constrain((int)(al["volume"] | 20), 1, 100);
      state.alarmRampSec = constrain((int)(al["ramp"] | 60), 0, 600);
    }
  }
  if (d["secure"].is<JsonObject>() && !secure::restoreFrom(d["secure"])) ok = false;
  if (d["ha"].is<JsonObject>()) ha::configure(d["ha"]);
  if (d["lightScenes"].is<JsonArray>()) scenes::restore(d["lightScenes"]);
  if (d["moods"].is<JsonArray>()) moods::restore(d["moods"]);
  if (d["wxAlerts"].is<JsonObject>()) wxalerts::importJson(d["wxAlerts"]);
  if (d["cloud"].is<JsonObject>()) {
    String err;
    if (!cloud::configure(d["cloud"], err)) ok = false;
  }
  touchState();
  return ok;
}

// Main loop: apply a backup file. Format 2 is written as it is and the radio restarts with it
// (restart set), the same as an update from the version that made it; older files are applied
// field by field.
static bool applyRestore(const String& body, String& err, bool& restart) {
  JsonDocument d;
  if (deserializeJson(d, body) || (d["app"] != "shantyman-radio" && d["app"] != "philco-radio")) return false;  // older backups too
  if ((d["format"] | 1) < 2) return applyRestoreV1(d);
  if (!settings::importJson(d.as<JsonObjectConst>(), err)) return false;
  restart = true;
  return err.isEmpty();
}

static String setupUrl() { return "http://" + WiFi.softAPIP().toString() + "/setup.html"; }

// data/setup.html, built into the firmware (platformio.ini: board_build.embed_txtfiles), so the
// setup network doesn't depend on the web files being on the radio. A text embed ends in a NUL.
extern const uint8_t setupHtmlStart[] asm("_binary_data_setup_html_start");
extern const uint8_t setupHtmlEnd[] asm("_binary_data_setup_html_end");

// Only requests that came in on the setup network's own address, while it's up. (The library's
// ON_AP_FILTER only checks "not the home-network address", which the HTTPS front end's requests on
// 127.0.0.1 pass too: they'd all be sent to the setup page, and the setup routes would answer them.)
static bool onSetupNetwork(AsyncWebServerRequest* r) {
  return netcfg::inSetupPortal() && r->client() && r->client()->localIP() == WiFi.softAPIP();
}

// Setup-network routes. Registered first and filtered to the "Shantyman-Setup" access point,
// so they're live whenever that network is open and invisible on your home WiFi.
static void registerSetupRoutes() {
  // The networks the radio can see (it only joins 2.4 GHz ones, so not always what the phone
  // sees), kept by the setup network's own scanning: reading the list never scans. ?rescan=1
  // ("Look again") starts the list afresh; "scanning" says that full scan is still running.
  server.on("/api/scan", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (r->hasParam("rescan")) netcfg::lookAgain();
    bool scanning = false;
    std::vector<netcfg::SeenNet> nets = netcfg::seenNetworks(scanning);
    JsonDocument d;
    d["scanning"] = scanning;
    JsonArray a = d["nets"].to<JsonArray>();
    for (auto& x : nets) {
      JsonObject o = a.add<JsonObject>();
      o["ssid"] = x.ssid;
      o["rssi"] = x.rssi;
      o["lock"] = x.lock;
    }
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
  }).setFilter(onSetupNetwork);
  // Save joins the home Wi-Fi straight away with the setup network still up, so the page can
  // show the radio's real address (no relying on .local names); then the radio restarts.
  server.on("/api/setup", HTTP_POST, [](AsyncWebServerRequest* r) {
    auto val = [&](const char* k) { return r->hasParam(k, true) ? r->getParam(k, true)->value() : String(); };
    if (netcfg::save(val("ssid"), val("pass"), val("wiim"), val("ui"))) {
      log_event("Setup network: Wi-Fi saved (%s), joining it", val("ssid").c_str());
      netcfg::setFindMe(val("findMe") == "1");  // the checkbox; unticked = never reported online
      setupJoinAt = millis();
      setupDone = false;
      netcfg::joinFromSetup();
      r->send(200, "application/json", "{\"ok\":true}");
    } else {
      r->send(400, "application/json", "{\"ok\":false,\"error\":\"Pick your Wi-Fi network.\"}");
    }
  }).setFilter(onSetupNetwork);
  server.on("/api/setupStatus", HTTP_GET, [](AsyncWebServerRequest* r) {
    JsonDocument d;
    wl_status_t st = WiFi.status();
    bool up = st == WL_CONNECTED && (uint32_t)WiFi.localIP() != 0;
    d["id"] = cloud::radioId();         // for following the radio from the home Wi-Fi if this phone drops off
    d["service"] = cloud::serviceUrl();
    if (!setupJoinAt) d["state"] = "idle";
    else if (up) {
      d["state"] = "connected";
      d["ip"] = WiFi.localIP().toString();
      d["name"] = netcfg::liveHostName() + ".local";
    } else if (st == WL_NO_SSID_AVAIL) {
      d["state"] = "failed";
      d["error"] = "The radio can't see that network. Check the name, and that it's in range.";
    } else if (st == WL_CONNECT_FAILED || millis() - setupJoinAt > 30000) {
      d["state"] = "failed";
      d["error"] = "That didn't connect. Check the password and try again.";
    } else {
      d["state"] = "joining";
    }
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
  }).setFilter(onSetupNetwork);
  server.on("/api/setupDone", HTTP_POST, [](AsyncWebServerRequest* r) {  // the phone has the address
    setupDone = true;
    r->send(200, "application/json", "{\"ok\":true}");
  }).setFilter(onSetupNetwork);
  server.on("/setup.html", HTTP_GET, [](AsyncWebServerRequest* r) {
    log_i("Setup network: setup page sent");
    AsyncWebServerResponse* res = r->beginResponse(200, "text/html", setupHtmlStart, (size_t)(setupHtmlEnd - setupHtmlStart) - 1);
    res->addHeader("Cache-Control", "no-store");
    r->send(res);
  }).setFilter(onSetupNetwork);
  // Anything else on the setup network (phones probing for internet) gets the setup page.
  server.on("/*", HTTP_ANY, [](AsyncWebServerRequest* r) {
    log_i("Setup network: %s http://%s%s -> the setup page", r->methodToString(), r->host().c_str(), r->url().c_str());
    r->redirect(setupUrl());
  }).setFilter(onSetupNetwork);
}

void enqueueCommand(const char* json, uint8_t role, const char* profiles) {
  size_t n = strlen(json);
  if (n >= sizeof(WebCmd::json)) return;
  WebCmd c{};
  memcpy(c.json, json, n + 1);
  c.role = role;
  strlcpy(c.profiles, profiles ? profiles : "", sizeof c.profiles);
  xQueueSend(cmdQueue, &c, 0);
}
String password() { return uiPassword; }
String guestToken() { return guestKey(); }

void begin(const char* password) {
  cmdQueue = xQueueCreate(16, sizeof(WebCmd));
  mem::mustStart(cmdQueue, "app commands (queue)");
  pendingLock = xSemaphoreCreateMutex();
  mem::mustStart(pendingLock, "app commands (lock)");
  registerSetupRoutes();
  uiPassword = password;
  sessionToken = newToken();
  newGuestKey();

  // The WebSocket can't do HTTP basic auth reliably on phones, so the page fetches a
  // session token (behind basic auth) and passes it as ?t= when opening the socket.
  ws.handleHandshake([](AsyncWebServerRequest* r) {
    return r->hasParam("t") && r->getParam("t")->value() == sessionToken;
  });
  ws.onEvent(onWsEvent);
  server.addHandler(&ws);

  // Guests: /guest?k=<code> (the QR code) opens the display page; it trades the code for a
  // session on /wsg, where only everyday commands work. No password, and no app to install.
  wsg.handleHandshake([](AsyncWebServerRequest* r) {
    return state.guestOn && r->hasParam("t") && r->getParam("t")->value() == guestKey();
  });
  wsg.onEvent(onGuestEvent);
  server.addHandler(&wsg);
  server.on("/api/guest", HTTP_GET, [](AsyncWebServerRequest* r) {
    String k = r->hasParam("k") ? r->getParam("k")->value() : "";
    if (!state.guestOn) return r->send(403, "application/json", "{\"error\":\"off\"}");
    if (!state.guestOpen && (k.isEmpty() || guestlinks::match(k.c_str()).isEmpty()))
      return r->send(403, "application/json", "{\"error\":\"code\"}");
    r->send(200, "application/json", "{\"token\":\"" + guestKey() + "\"}");
  });
  // The saved station lists, read-only, for a guest page's station picker.
  server.on("/api/guest/stations", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (!state.guestOn || !r->hasParam("t") || r->getParam("t")->value() != guestKey()) return r->send(403);
    String s = radio::stationsJson();
    if (s.isEmpty()) return r->send(503, "text/plain", "The radio is short of memory just now: try again in a minute.");
    r->send(200, "application/json", s);
  });
  server.on("/guest", HTTP_GET, [](AsyncWebServerRequest* r) {
    String k = r->hasParam("k") ? r->getParam("k")->value() : "";
    r->redirect(k.isEmpty() ? "/display.html?guest=1" : "/display.html?guest=1&k=" + k);
  });

  server.on("/api/token", HTTP_GET, [](AsyncWebServerRequest* r) {
    r->send(200, "application/json", "{\"token\":\"" + sessionToken + "\"}");
  }).setAuthentication("shantyman", uiPassword.c_str());

  // Live music levels for the app's meter (polled only while Light colors is open).
  // Music library (media servers on the network, the WiiM's USB drive). Specific paths first:
  // "/api/lib" alone would also match them.
  // Owners (password) or guest pages (?t=<guest session>) only, so a phone on the guest network
  // can't play things once guest access is off.
  auto libOk = [](AsyncWebServerRequest* r) {
    if (state.guestOn && r->hasParam("t") && r->getParam("t")->value() == guestKey()) return true;
    if (r->authenticate("shantyman", uiPassword.c_str())) return true;
    r->requestAuthentication();
    return false;
  };
  auto libReply = [](AsyncWebServerRequest* r, uint32_t req) {
    r->send(req ? 200 : 503, "application/json", String("{\"req\":") + req + "}");
  };
  auto arg = [](AsyncWebServerRequest* r, const char* k, const char* def = "") {
    return r->hasParam(k) ? r->getParam(k)->value() : String(def);
  };
  server.on("/api/lib/queue.m3u", HTTP_GET, [](AsyncWebServerRequest* r) {
    String m = library::queueM3u(r->hasParam("q") ? r->getParam("q")->value() : "");
    if (m.isEmpty()) return r->send(404, "text/plain", "Not found");
    r->send(200, "audio/x-mpegurl", m);
  });
  // Adding or removing a server by address is for the owner only.
  server.on("/api/lib/addserver", HTTP_GET, [=](AsyncWebServerRequest* r) {
    if (!r->authenticate("shantyman", uiPassword.c_str())) return r->requestAuthentication();
    libReply(r, library::addServer(arg(r, "addr")));
  });
  server.on("/api/lib/rmserver", HTTP_GET, [=](AsyncWebServerRequest* r) {
    if (!r->authenticate("shantyman", uiPassword.c_str())) return r->requestAuthentication();
    libReply(r, library::removeServer(arg(r, "addr")));
  });
  server.on("/api/lib/discover", HTTP_GET, [=](AsyncWebServerRequest* r) { if (libOk(r)) libReply(r, library::discover()); });
  server.on("/api/lib/browse", HTTP_GET, [=](AsyncWebServerRequest* r) {
    if (libOk(r)) libReply(r, library::browse(arg(r, "server", "0").toInt(), arg(r, "id", "0"), arg(r, "start", "0").toInt()));
  });
  server.on("/api/lib/usb", HTTP_GET, [=](AsyncWebServerRequest* r) { if (libOk(r)) libReply(r, library::usbList()); });
  server.on("/api/lib/play", HTTP_GET, [=](AsyncWebServerRequest* r) {
    if (libOk(r)) libReply(r, library::playDlna(arg(r, "server", "0").toInt(), arg(r, "id", "0"), arg(r, "i", "0").toInt()));
  });
  server.on("/api/lib/usbplay", HTTP_GET, [=](AsyncWebServerRequest* r) { if (libOk(r)) libReply(r, library::playUsb(arg(r, "i", "1").toInt())); });
  server.on("/api/lib", HTTP_GET, [=](AsyncWebServerRequest* r) {
    if (!libOk(r)) return;
    JsonDocument d;
    library::toJson(d.to<JsonObject>());
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
  });

  server.on("/api/music", HTTP_GET, [](AsyncWebServerRequest* r) {
    shantyman::MusicFeatures f = music::features();
    JsonDocument d;
    d["present"] = f.present;
    d["active"] = f.active;
    d["level"] = f.level;
    d["bass"] = f.bass;
    d["beats"] = f.beats;
    JsonArray b = d["bands"].to<JsonArray>();
    for (float v : f.bands) b.add(v);
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
  }).setAuthentication("shantyman", uiPassword.c_str());

  server.on("/api/state", HTTP_GET, [](AsyncWebServerRequest* r) {
    String js = snapshotFor(snapState);
    if (js.isEmpty()) return r->send(503, "application/json", "{\"error\":\"The radio is busy. Try again.\"}");
    r->send(200, "application/json", js);
  }).setAuthentication("shantyman", uiPassword.c_str());

  server.on("/api/stations", HTTP_GET, [](AsyncWebServerRequest* r) {
    String s = radio::stationsJson();
    if (s.isEmpty()) return r->send(503, "text/plain", "The radio is short of memory just now: try again in a minute.");  // never an empty list the app might save back
    r->send(200, "application/json", s);
  }).setAuthentication("shantyman", uiPassword.c_str());

  auto* saveHandler = new AsyncCallbackJsonWebHandler(
      "/api/stations", [](AsyncWebServerRequest* r, JsonVariant& json) {
        String body;
        serializeJson(json, body);
        xSemaphoreTake(pendingLock, portMAX_DELAY);
        pendingStations = body;
        xSemaphoreGive(pendingLock);
        r->send(202, "application/json", "{\"ok\":true}");
      });
  saveHandler->setMethod(HTTP_POST);
  saveHandler->setMaxContentLength(98304);  // a big EiBi import is tens of kB
  saveHandler->setAuthentication("shantyman", uiPassword.c_str());
  server.addHandler(saveHandler);

  server.on("/api/health", HTTP_GET, [](AsyncWebServerRequest* r) {
    String js = snapshotFor(snapHealth);
    if (js.isEmpty()) return r->send(503, "application/json", "{\"error\":\"The radio is busy. Try again.\"}");
    r->send(200, "application/json", js);
  }).setAuthentication("shantyman", uiPassword.c_str());
  server.on("/api/local", HTTP_GET, [](AsyncWebServerRequest* r) {
    String s = local::json();
    if (s.isEmpty()) return r->send(503, "text/plain", "The radio is short of memory just now: try again in a minute.");
    r->send(200, "application/json", s);
  }).setAuthentication("shantyman", uiPassword.c_str());

  // Backup: everything you set up, in one file. Restore takes the same file.
  // The artwork for what's playing (art.h): only ever that one picture, so nothing to ask for.
  server.on("/api/art", HTTP_GET, [](AsyncWebServerRequest* r) {
    uint8_t* data = nullptr;
    size_t len = 0;
    String type;
    if (!art::copy(data, len, type)) return r->send(404, "text/plain", "No artwork");
    std::shared_ptr<uint8_t> keep(data, heap_caps_free);  // freed when the response is done
    AsyncWebServerResponse* res = r->beginResponse(type, len, [keep, len](uint8_t* out, size_t max, size_t index) -> size_t {
      if (index >= len) return 0;
      size_t n = std::min(max, len - index);
      memcpy(out, keep.get() + index, n);
      return n;
    });
    res->addHeader("Cache-Control", "private, max-age=86400");  // the address changes with the picture
    res->addHeader("X-Content-Type-Options", "nosniff");
    r->send(res);
  }).setAuthentication("shantyman", uiPassword.c_str());

  server.on("/api/backup", HTTP_GET, [](AsyncWebServerRequest* r) {
    String body = backupJson();
    if (body.isEmpty()) return r->send(503, "text/plain", "The radio is short of memory just now, so it couldn't make the backup: try again in a minute.");
    AsyncWebServerResponse* res = r->beginResponse(200, "application/json", body);
    res->addHeader("Content-Disposition", "attachment; filename=\"shantyman-backup.json\"");
    r->send(res);
  }).setAuthentication("shantyman", uiPassword.c_str());

  auto* restoreHandler = new AsyncCallbackJsonWebHandler(
      "/api/restore", [](AsyncWebServerRequest* r, JsonVariant& json) {
        if (json["app"] != "shantyman-radio" && json["app"] != "philco-radio") {  // older backups too
          r->send(400, "application/json", "{\"ok\":false,\"error\":\"Not a Shantyman backup file\"}");
          return;
        }
        String body;
        serializeJson(json, body);
        xSemaphoreTake(pendingLock, portMAX_DELAY);
        pendingRestore = body;
        xSemaphoreGive(pendingLock);
        r->send(202, "application/json", "{\"ok\":true}");
      });
  restoreHandler->setMethod(HTTP_POST);
  restoreHandler->setMaxContentLength(1024 * 1024);  // your own display effects can be 256 kB of it
  restoreHandler->setAuthentication("shantyman", uiPassword.c_str());
  server.addHandler(restoreHandler);

  // Front-panel control map (too big for a WebSocket command).
  server.on("/api/controls", HTTP_GET, [](AsyncWebServerRequest* r) {
    String js = snapshotFor(snapControls);
    if (js.isEmpty()) return r->send(503, "application/json", "{\"error\":\"The radio is busy. Try again.\"}");
    r->send(200, "application/json", js);
  }).setAuthentication("shantyman", uiPassword.c_str());
  // Alexa and Google through AWS: settings (admin; the certificate and key are too big for a
  // WebSocket command).
  // Named guest links (admins: the HTTPS front end only lets admins reach /api/guestlinks).
  server.on("/api/guestlinks", HTTP_GET, [](AsyncWebServerRequest* r) {
    JsonDocument d;
    guestlinks::listJson(d["links"].to<JsonArray>());
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
  }).setAuthentication("shantyman", uiPassword.c_str());
  auto* glHandler = new AsyncCallbackJsonWebHandler("/api/guestlinks", [](AsyncWebServerRequest* r, JsonVariant& json) {
    String err;
    if (json["add"].is<JsonObject>()) {
      guestlinks::add((const char*)(json["add"]["name"] | ""), json["add"]["days"] | -1, err);
    } else if (json["remove"].is<const char*>()) {
      String id = (const char*)json["remove"];
      if (guestlinks::remove(id)) secure::endLinkSessions(id);  // their guests are signed out
      else err = "That link is already gone.";
    } else {
      err = "Nothing to do.";
    }
    JsonDocument d;
    if (err.length()) d["error"] = err;
    guestlinks::listJson(d["links"].to<JsonArray>());
    String out;
    serializeJson(d, out);
    r->send(err.length() ? 400 : 200, "application/json", out);
  });
  glHandler->setMethod(HTTP_POST);
  glHandler->setMaxContentLength(1024);
  glHandler->setAuthentication("shantyman", uiPassword.c_str());
  server.addHandler(glHandler);
  server.on("/api/cloud", HTTP_GET, [](AsyncWebServerRequest* r) {
    JsonDocument d;
    cloud::addStatus(d.to<JsonObject>());
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
  }).setAuthentication("shantyman", uiPassword.c_str());
  auto* cloudHandler = new AsyncCallbackJsonWebHandler("/api/cloud", [](AsyncWebServerRequest* r, JsonVariant& json) {
    String err;
    if (!cloud::configure(json, err)) {
      JsonDocument e;
      e["error"] = err;
      String out;
      serializeJson(e, out);
      r->send(400, "application/json", out);
      return;
    }
    JsonDocument d;
    cloud::addStatus(d.to<JsonObject>());
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
  });
  cloudHandler->setMethod(HTTP_POST);
  cloudHandler->setMaxContentLength(12288);
  cloudHandler->setAuthentication("shantyman", uiPassword.c_str());
  server.addHandler(cloudHandler);
  auto* controlsHandler = new AsyncCallbackJsonWebHandler(
      "/api/controls", [](AsyncWebServerRequest* r, JsonVariant& json) {
        String body;
        serializeJson(json, body);
        xSemaphoreTake(pendingLock, portMAX_DELAY);
        pendingControls = body;
        xSemaphoreGive(pendingLock);
        r->send(202, "application/json", "{\"ok\":true}");
      });
  controlsHandler->setMethod(HTTP_POST);
  controlsHandler->setMaxContentLength(16384);
  controlsHandler->setAuthentication("shantyman", uiPassword.c_str());
  server.addHandler(controlsHandler);

  // Announcement clips, /announce/<id>.mp3: the WiiM fetches them (no password); upload/reset from
  // the app. Every clip id, the weather ones included, from wherever it is now (announce::clipFile).
  server.on("/announce/*", HTTP_GET, [](AsyncWebServerRequest* r) {
    String id = r->url().substring(strlen("/announce/"));
    if (id.endsWith(".wav")) {  // a frequency reading, joined from units for this request
      id.remove(id.length() - 4);
      size_t len = 0;
      std::shared_ptr<uint8_t> keep = announce::reading(id.c_str(), len);
      if (!keep) return r->send(404);
      AsyncWebServerResponse* res = r->beginResponse("audio/wav", len, [keep, len](uint8_t* out, size_t max, size_t index) -> size_t {
        if (index >= len) return 0;
        size_t n = std::min(max, len - index);
        memcpy(out, keep.get() + index, n);
        return n;
      });
      return r->send(res);
    }
    if (!id.endsWith(".mp3")) return r->send(404);
    id.remove(id.length() - 4);
    if (!announce::validId(id.c_str())) return r->send(404);
    String path;
    fs::FS& f = announce::clipFile(id.c_str(), path);
    if (!f.exists(path)) return r->send(404);
    r->send(f, path, "audio/mpeg");
  });
  server.on(
      "/api/announce", HTTP_POST,
      [](AsyncWebServerRequest* r) {
        bool ok = r->_tempObject != nullptr;  // set when the upload was accepted
        r->send(ok ? 200 : 400, "application/json",
                ok ? "{\"ok\":true}" : String("{\"ok\":false,\"error\":\"") + announceUploadError + "\"}");
        touchState(false);
      },
      [](AsyncWebServerRequest* r, const String&, size_t index, uint8_t* data, size_t len, bool final) {
        // One upload at a time (the file and flags are shared), and never one that would leave
        // the flash too full for the radio's own files (accounts, sessions, station lists).
        static File f;
        static bool tooBig = false, failed = false;
        static AsyncWebServerRequest* owner = nullptr;
        static uint32_t lastChunk = 0;  // an upload that stalls (phone went away) frees the slot
        constexpr size_t MAX_CLIP = 400 * 1024, KEEP_FREE = 512 * 1024;
        String id = r->hasParam("id") ? r->getParam("id")->value() : "";
        if (!announce::validId(id.c_str())) return;
        String path = "/announce/custom/" + id + ".mp3";
        if (settings::filesPaused()) {  // the web files are being replaced: nothing can be written now
          announceUploadError = "The radio is updating just now — try again in a minute.";
          if (owner == r) {  // let go of the file before the file system goes away
            if (f) f.close();
            failed = true;
            owner = nullptr;
          }
          return;
        }
        if (index == 0) {
          if (owner && owner != r && millis() - lastChunk > 30000) {
            if (f) f.close();
            owner = nullptr;
          }
          if (owner && owner != r) { announceUploadError = "Another recording is uploading — try again in a moment."; return; }
          owner = r;
          // A phone that goes away mid-upload frees the slot at once (and its request's address
          // can't be mistaken for a later upload's).
          r->onDisconnect([r, path]() {
            if (owner != r) return;
            owner = nullptr;
            if (f) f.close();
            LittleFS.remove(path + ".tmp");
          });
          tooBig = false;
          announceUploadError = "That file is over 400 kB.";
          size_t freeNow = LittleFS.totalBytes() - LittleFS.usedBytes();
          size_t replacing = LittleFS.exists(path) ? LittleFS.open(path).size() : 0;
          if (freeNow + replacing < MAX_CLIP + KEEP_FREE) {
            tooBig = true;
            announceUploadError = "The radio's storage is nearly full — reset another recording first.";
          }
          LittleFS.mkdir("/announce");
          LittleFS.mkdir("/announce/custom");
          if (!tooBig) f = LittleFS.open(path + ".tmp", "w");  // settings: /announce/custom/
          failed = !tooBig && !f;
        }
        if (owner != r) return;
        lastChunk = millis();
        if (index + len > MAX_CLIP) tooBig = true;
        if (f && !tooBig && !failed && f.write(data, len) != len) failed = true;
        if (final) {
          owner = nullptr;
          if (f) f.close();
          // Renamed over the old one in one step: there's always a whole recording, old or new.
          if (!tooBig && !failed && index + len > 0 && LittleFS.rename(path + ".tmp", path)) {  // settings: /announce/custom/
            if (!r->_tempObject) r->_tempObject = malloc(1);  // marks success; the server frees it
            if (!r->_tempObject) log_w("web: the recording was saved, but the app may be told it wasn't (out of memory)");
          } else {
            if (failed) announceUploadError = "Couldn't save it: the radio's storage may be full.";
            LittleFS.remove(path + ".tmp");
          }
        }
      }).setAuthentication("shantyman", uiPassword.c_str());
  // Your own full-screen effects (admins): one vis-custom.js beside the display page, loaded by
  // every display (the plug-in API is in data/vis.js). Up to 256 kB; DELETE removes it.
  server.on(
      "/api/viscustom", HTTP_POST,
      [](AsyncWebServerRequest* r) {
        bool ok = r->_tempObject != nullptr;
        r->send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"Couldn't save it (over 256 kB, or the radio's storage is nearly full).\"}");
        touchState(false);
      },
      [](AsyncWebServerRequest* r, const String&, size_t index, uint8_t* data, size_t len, bool final) {
        static File f;
        static bool bad = false;  // too big, no room, or a write that didn't go in
        static AsyncWebServerRequest* owner = nullptr;  // one upload at a time: the file is shared
        static uint32_t lastChunk = 0;
        constexpr size_t MAX_JS = 256 * 1024, KEEP_FREE = 512 * 1024;
        if (settings::filesPaused()) {  // the web files are being replaced: nothing can be written now
          if (owner == r) {  // let go of the file before the file system goes away
            if (f) f.close();
            bad = true;
            owner = nullptr;
          }
          return;
        }
        if (index == 0) {
          if (owner && owner != r && millis() - lastChunk < 30000) return;  // another one is going
          owner = r;
          r->onDisconnect([r]() {
            if (owner != r) return;
            owner = nullptr;
            if (f) f.close();
            LittleFS.remove("/vis-custom.js.tmp");
          });
          size_t freeNow = LittleFS.totalBytes() - LittleFS.usedBytes();
          size_t replacing = LittleFS.exists("/vis-custom.js") ? LittleFS.open("/vis-custom.js").size() : 0;
          bad = freeNow + replacing < MAX_JS + KEEP_FREE;
          if (f) f.close();
          if (!bad) f = LittleFS.open("/vis-custom.js.tmp", "w");
          bad |= !f;
        }
        if (owner != r) return;
        lastChunk = millis();
        if (index + len > MAX_JS) bad = true;
        if (f && !bad && f.write(data, len) != len) bad = true;
        if (final) {
          owner = nullptr;
          if (f) f.close();
          if (!bad && index + len > 0 && LittleFS.rename("/vis-custom.js.tmp", "/vis-custom.js")) {
            if (!r->_tempObject) r->_tempObject = malloc(1);
            if (!r->_tempObject) log_w("web: the effects were saved, but the app may be told they weren't (out of memory)");
          } else {
            LittleFS.remove("/vis-custom.js.tmp");
          }
        }
      }).setAuthentication("shantyman", uiPassword.c_str());
  server.on("/api/viscustom", HTTP_DELETE, [](AsyncWebServerRequest* r) {
    LittleFS.remove("/vis-custom.js");
    r->send(200, "application/json", "{\"ok\":true}");
    touchState(false);
  }).setAuthentication("shantyman", uiPassword.c_str());
  server.on("/api/announce", HTTP_DELETE, [](AsyncWebServerRequest* r) {
    String id = r->hasParam("id") ? r->getParam("id")->value() : "";
    if (announce::validId(id.c_str())) LittleFS.remove("/announce/custom/" + id + ".mp3");
    r->send(200, "application/json", "{\"ok\":true}");
    touchState(false);
  }).setAuthentication("shantyman", uiPassword.c_str());

  server.on("/api/restart", HTTP_POST, [](AsyncWebServerRequest* r) {
    pendingRestart = true;
    r->send(202, "application/json", "{\"ok\":true}");
  }).setAuthentication("shantyman", uiPassword.c_str());

  auto filesHere = [](AsyncWebServerRequest*) { return !settings::filesPaused(); };  // not mid-update
  // The WiiM fetches the static clip itself, so it must be reachable without a password.
  server.serveStatic("/static.wav", LittleFS, "/static.wav").setFilter(filesHere);
  server.serveStatic("/", LittleFS, "/")
      .setDefaultFile("display.html")
      .setFilter(filesHere)
      .setAuthentication("shantyman", uiPassword.c_str());

  server.onNotFound([](AsyncWebServerRequest* r) {
    log_i("web: not found: %s %s (to %s)", r->methodToString(), r->url().c_str(), r->client()->localIP().toString().c_str());
    r->send(404, "text/plain", "Not found");
  });
  server.listenOn(IPAddress(127, 0, 0, 1));  // HTTPS front end only; port 80 stays closed
}

void broadcast(const String& js) {
  ws.textAll(js);
  secure::broadcastMusic(js.c_str());
}

String selfUrl(const String& path) {
  return "https://" + netlink::ip().toString() + path;
}

void loop(uint32_t now) {
  // Setup finished: restart into normal running once the phone has the address (or after 3 minutes, in case
  // the phone dropped off the setup network and needs time to rejoin it and see the address).
  if (setupJoinAt && WiFi.status() == WL_CONNECTED && (setupDone || now - setupJoinAt > 180000)) {
    setupJoinAt = 0;
    netcfg::holdPortal(false);
    pendingRestart = true;
  }
  if (setupJoinAt && WiFi.status() != WL_CONNECTED && now - setupJoinAt > 300000) {  // gave up: let it retry as usual
    setupJoinAt = 0;
    netcfg::holdPortal(false);
  }
  guestTick(now);
  // The first-time setup page (Shantyman-Setup Wi-Fi) is plain http on that network's own address,
  // and only while it is up: phones only pop up a setup page that way.
  if (netcfg::inSetupPortal() && !setupListener) {
    setupListener = server.listenOn(WiFi.softAPIP());
    log_event("Setup network: setup page at http://%s", WiFi.softAPIP().toString().c_str());
  }
  else if (!netcfg::inSetupPortal() && setupListener) { setupListener->end(); delete setupListener; setupListener = nullptr; }
  WebCmd c{};
  while (xQueueReceive(cmdQueue, &c, 0) == pdTRUE) handleCommand(c.json, (shantyman::Role)c.role, c.profiles);

  String stationsBody;
  xSemaphoreTake(pendingLock, portMAX_DELAY);
  if (!pendingStations.isEmpty()) {
    stationsBody = pendingStations;
    pendingStations = "";
  }
  xSemaphoreGive(pendingLock);
  String controlsBody;
  xSemaphoreTake(pendingLock, portMAX_DELAY);
  if (!pendingControls.isEmpty()) {
    controlsBody = pendingControls;
    pendingControls = "";
  }
  xSemaphoreGive(pendingLock);
  if (!controlsBody.isEmpty()) {
    JsonDocument d;
    bool ok = !deserializeJson(d, controlsBody) && panel::fromJson(d.as<JsonVariantConst>());
    ws.textAll(ok ? "{\"type\":\"controlsSaved\",\"ok\":true}" : "{\"type\":\"controlsSaved\",\"ok\":false}");
  }

  String restoreBody;
  xSemaphoreTake(pendingLock, portMAX_DELAY);
  if (!pendingRestore.isEmpty()) {
    restoreBody = pendingRestore;
    pendingRestore = "";
  }
  xSemaphoreGive(pendingLock);
  if (!restoreBody.isEmpty()) {
    String err;
    bool restart = false;
    bool ok = applyRestore(restoreBody, err, restart);
    JsonDocument m;
    m["type"] = "restored";
    m["ok"] = ok;
    if (err.length()) m["error"] = err;
    if (restart) m["restarting"] = true;
    String msg;
    serializeJson(m, msg);
    ws.textAll(msg);
    if (restart) {  // straight away, so nothing in memory is saved over what was restored
      delay(1200);    // the message goes out first
      ESP.restart();
    }
  }

  if (!stationsBody.isEmpty()) {
    bool ok = radio::saveStations(stationsBody);
    ws.textAll(ok ? "{\"type\":\"stationsSaved\",\"ok\":true}"
                  : "{\"type\":\"stationsSaved\",\"ok\":false}");
  }

  if (pendingWifiReset) {
    netcfg::clearWifi();
    pendingRestart = true;
  }
  if (pendingRestart) {
    delay(300);
    ESP.restart();
  }

  static uint32_t lastRooms = 0;  // multiroom scan results arrive from the network task
  if (net::roomsSeq() != lastRooms) {
    lastRooms = net::roomsSeq();
    touchState(false);
  }
  static uint32_t lastNet = 0;  // the app's network list, or a network being tried
  if (netlink::seq() != lastNet) {
    lastNet = netlink::seq();
    touchState(false);
  }
  static uint32_t lastAmp = 0;
  if (net::ampSeq() != lastAmp) {
    lastAmp = net::ampSeq();
    touchState(false);
  }
  static uint32_t lastPresets = 0;
  static bool lastPresetsBusy = false;
  if (net::presetsSeq() != lastPresets || net::presetsBusy() != lastPresetsBusy) {
    lastPresets = net::presetsSeq();
    lastPresetsBusy = net::presetsBusy();
    touchState(false);
  }
  static bool lastRoomsBusy = false;
  if (net::roomsBusy() != lastRoomsBusy) {
    lastRoomsBusy = net::roomsBusy();
    touchState(false);
  }

  static uint32_t lastPush = 0;
  if (now - lastPush >= 100 && stateDirtyForBroadcast()) {
    lastPush = now;
    if (ws.count() || wsg.count() || secure::clientCount()) {
      String js = stateJson();
      sendAll(js);
      secure::broadcastState(js);
      keepSnapshot(snapState, js);
    }
  }
  // Replies a web request is waiting for (see Snapshot).
  if (snapshotWanted(snapState)) keepSnapshot(snapState, stateJson());
  if (snapshotWanted(snapHealth)) keepSnapshot(snapHealth, streams::json());
  if (snapshotWanted(snapControls)) {
    JsonDocument d;
    panel::toJson(d.to<JsonObject>());
    String out;
    serializeJson(d, out);
    keepSnapshot(snapControls, std::move(out));
  }
  // Visualizer frames for a now-playing display, ~20 a second while one has asked lately.
  static uint32_t lastMusic = 0;
  if (musicWantedAt && now - musicWantedAt < 6000 && now - lastMusic >= 50 && (ws.count() || wsg.count() || secure::clientCount()) && ws.availableForWriteAll() && wsg.availableForWriteAll()) {
    lastMusic = now;
    shantyman::MusicFeatures f = music::features();
    char buf[160];
    int n = snprintf(buf, sizeof buf, "{\"type\":\"music\",\"p\":%d,\"a\":%d,\"l\":%d,\"b\":%d,\"bt\":%lu,\"f\":[",
                     f.present, f.active, (int)(f.level * 100), (int)(f.bass * 100), (unsigned long)f.beats);
    for (int i = 0; i < shantyman::MUSIC_BANDS; i++) n += snprintf(buf + n, sizeof buf - n, i ? ",%d" : "%d", (int)(f.bands[i] * 100));
    snprintf(buf + n, sizeof buf - n, "]}");
    sendAll(buf);
    secure::broadcastMusic(buf);
  }
  static uint32_t lastCleanup = 0;
  if (now - lastCleanup > 2000) {
    lastCleanup = now;
    ws.cleanupClients();
    wsg.cleanupClients();
  }
}

}  // namespace web
