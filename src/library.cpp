#include "web.h"
#include "library.h"

#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiUdp.h>

#include <vector>

#include "app_state.h"
#include "commands.h"
#include "net_task.h"
#include "upnp.h"
#include "url_util.h"
#include "wiim_client.h"
#include "netlink.h"
#include "mem.h"

namespace library {

using shantyman::LibEntry;

enum class Op : uint8_t { Discover, Browse, UsbList, PlayDlna, PlayUsb, ProbeServers, ProbeUsb };
struct Req {
  Op op;
  uint32_t seq;
  int server;
  uint32_t start;
  char id[200];
};

struct Server {
  String name, kind, controlUrl;
};
struct UsbTrack {
  String title, artist, album, file;
  uint32_t durMs = 0;
};

static QueueHandle_t queue;
static SemaphoreHandle_t lock;
struct Guard {
  Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(lock); }
};
static uint32_t nextSeq = 1;

// Shared results (under lock).
static std::vector<Server> servers;
static uint32_t answered = 0;  // request number the current result answers
static bool busy = false, discovering = false;
static String error;
static String view;  // "servers", "browse", "usb", "play"
static int viewServer = -1;
static String viewId;
static uint32_t viewStart = 0, viewTotal = 0;
static std::vector<LibEntry> entries;
static std::vector<UsbTrack> usb;
static String m3u;
static String m3uToken;  // the WiiM fetches the queue with it; a new one per queue
static volatile int8_t pendingSource = -1;  // set here, applied by the main loop (it owns `state`)
// What the quiet checks found, handed to the main loop: -1 not checked yet.
static volatile int8_t foundUsb = -1;      // 0 no drive (or nothing on it), 1 a drive with music
static volatile int16_t foundServers = -1;  // media servers answering
static volatile bool playUsbIfFound = false;  // USB was picked while it looked missing: play it if it turns up

// Reads at most `cap` bytes of a response body (a misbehaving device on the network can't make the
// radio run out of memory). False if the body was bigger or the read failed.
class Capped : public Stream {
 public:
  explicit Capped(size_t cap) : cap_(cap) { s.reserve(cap < 16384 ? cap : 16384); }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* b, size_t n) override {
    if (s.length() + n > cap_) { over = true; return 0; }
    s.concat((const char*)b, n);
    return n;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  String s;
  bool over = false;
 private:
  size_t cap_;
};
static bool bodyCapped(HTTPClient& http, size_t cap, String& out) {
  int size = http.getSize();
  if (size > (int)cap) return false;
  Capped c(cap);
  int n = http.writeToStream(&c);
  if (n < 0 || c.over) return false;
  out = c.s;
  return true;
}

// ------------------------------------------------------------------ DLNA

// Servers added by address, for media servers on another VLAN/subnet: multicast discovery
// (SSDP) doesn't cross routers, so these are asked directly.
static std::vector<String> manual;
static void loadManual() {
  Preferences p;
  p.begin("lib", true);
  String list = p.getString("servers", "");
  p.end();
  manual.clear();
  int i = 0;
  while (i < (int)list.length()) {
    int c = list.indexOf(',', i);
    if (c < 0) c = list.length();
    String a = list.substring(i, c);
    a.trim();
    if (a.length()) manual.push_back(a);
    i = c + 1;
  }
}
static void saveManual() {
  String list;
  for (auto& a : manual) list += (list.length() ? "," : "") + a;
  Preferences p;
  p.begin("lib", false);
  p.putString("servers", list);
  p.end();
}
// Where common servers keep their device description, tried if a server doesn't answer a direct
// SSDP search: Plex, MiniDLNA/ReadyMedia, Synology, Emby, Serviio, Twonky.
static const char* KNOWN_DESC[] = {":32469/DeviceDescription.xml", ":8200/rootDesc.xml", ":50001/desc/device.xml",
                                   ":8096/dlna/description.xml", ":8895/deviceDescription", ":9000/TMSDeviceDescription.xml"};

static std::vector<Server> findServers() {
  std::vector<String> locations;
  std::vector<String> direct;  // manual entries that are full description URLs
  std::vector<IPAddress> hosts;
  {
    Guard g;
    for (auto& a : manual) {
      if (a.startsWith("http")) { direct.push_back(a); continue; }
      String h = a;
      int colon = h.indexOf(':');
      if (colon > 0) h = h.substring(0, colon);
      IPAddress ip;
      if (ip.fromString(h) || WiFi.hostByName(h.c_str(), ip)) hosts.push_back(ip);
    }
  }
  WiFiUDP udp;
  if (udp.begin(50000 + (esp_random() % 1000))) {
    std::string msg = shantyman::ssdpSearch();
    for (int k = 0; k < 2; k++) {  // twice: UDP gets lost
      udp.beginPacket(IPAddress(239, 255, 255, 250), 1900);
      udp.write((const uint8_t*)msg.data(), msg.size());
      udp.endPacket();
      for (auto& ip : hosts) {  // the same search sent straight to each added server (unicast SSDP)
        udp.beginPacket(ip, 1900);
        udp.write((const uint8_t*)msg.data(), msg.size());
        udp.endPacket();
      }
      delay(100);
    }
    uint32_t t0 = millis();
    Scratch buf(1024);
    while (buf.ok() && millis() - t0 < 3000) {
      int n = udp.parsePacket();
      if (n <= 0) {
        delay(20);
        continue;
      }
      n = udp.read(buf.data(), buf.size() - 1);
      if (n <= 0) continue;
      buf.chars()[n] = 0;
      String loc = shantyman::ssdpLocation(buf.chars()).c_str();
      if (loc.isEmpty()) continue;
      bool dup = false;
      for (auto& l : locations) dup |= l == loc;
      if (!dup) locations.push_back(loc);
    }
    udp.stop();
  }
  for (auto& d : direct) locations.push_back(d);
  // Added servers that didn't answer: try where well-known servers keep their description.
  for (auto& ip : hosts) {
    bool answered = false;
    for (auto& l : locations) answered |= l.indexOf(ip.toString()) >= 0;
    if (answered) continue;
    for (const char* path : KNOWN_DESC) {
      String url = "http://" + ip.toString() + path;
      HTTPClient http;
      http.setTimeout(1500);
      if (!http.begin(url)) continue;
      String body;
      bool ok = http.GET() == 200 && bodyCapped(http, 64 * 1024, body) && body.indexOf("ContentDirectory") >= 0;
      http.end();
      if (ok) { locations.push_back(url); break; }
    }
  }
  std::vector<Server> found;
  for (auto& loc : locations) {
    HTTPClient http;
    http.setTimeout(3000);
    if (!http.begin(loc)) continue;
    String body;
    if (http.GET() == 200 && bodyCapped(http, 64 * 1024, body)) {
      shantyman::MediaServer ms;
      if (shantyman::parseMediaServer(body.c_str(), loc.c_str(), ms) && shantyman::libraryUrlsSafe(loc.c_str(), ms.controlUrl)) {
        bool dup = false;
        for (auto& s : found) dup |= s.controlUrl == ms.controlUrl.c_str();
        if (!dup) found.push_back({ms.name.c_str(), "dlna", ms.controlUrl.c_str()});
      }
    }
    http.end();
  }
  log_i("library: %u media server(s)", (unsigned)found.size());
  return found;
}

static void doDiscover() {
  std::vector<Server> found = findServers();
  foundServers = (int16_t)found.size();
  Guard g;
  servers = found;
  view = "servers";
  error = found.empty() ? "No media servers found. In Plex, turn on Settings → DLNA → Enable the DLNA server. "
                          "If the server is on another network (VLAN), add it by address below." : "";
}

static bool browseOnce(const String& controlUrl, const String& id, uint32_t start, uint32_t count, shantyman::BrowseResult& out) {
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(controlUrl)) return false;
  http.addHeader("Content-Type", "text/xml; charset=\"utf-8\"");
  http.addHeader("SOAPACTION", shantyman::BROWSE_ACTION);
  int code = http.POST(String(shantyman::browseRequest(id.c_str(), start, count).c_str()));
  String body;
  if (code == 200 && bodyCapped(http, 768 * 1024, body)) out = shantyman::parseBrowse(body.c_str());
  else if (code == 200) log_w("library: browse %s answer too big", id.c_str());
  else log_w("library: browse %s -> HTTP %d", id.c_str(), code);
  http.end();
  return out.ok;
}

static Server serverAt(int i) {
  Guard g;
  return (i >= 0 && i < (int)servers.size()) ? servers[i] : Server{};
}

static void doBrowse(const Req& r) {
  Server s = serverAt(r.server);
  shantyman::BrowseResult b;
  bool ok = !s.controlUrl.isEmpty() && browseOnce(s.controlUrl, r.id, r.start, 50, b);
  Guard g;
  view = "browse";
  viewServer = r.server;
  viewId = r.id;
  viewStart = r.start;
  viewTotal = b.total;
  entries = b.entries;
  error = ok ? "" : (s.controlUrl.isEmpty() ? "Pick a media server first." : "The media server didn't answer.");
}

static void doPlayDlna(const Req& r) {
  Server s = serverAt(r.server);
  std::vector<LibEntry> all;
  uint32_t total = 1;
  for (uint32_t start = 0; start < total && start < 500;) {  // the whole album/folder (up to 500)
    shantyman::BrowseResult b;
    if (s.controlUrl.isEmpty() || !browseOnce(s.controlUrl, r.id, start, 100, b)) break;
    total = b.total;
    if (b.entries.empty()) break;
    start += b.entries.size();
    for (auto& e : b.entries) all.push_back(e);
  }
  // index counts tracks only (containers in the same folder don't shift it)
  std::vector<LibEntry> tracks;
  for (auto& e : all)
    if (!e.container && !e.url.empty()) tracks.push_back(e);
  bool ok = r.start < tracks.size();
  if (ok) {
    // From the chosen track to the end (setPlayerCmd:playindex would allow going back to earlier
    // tracks, but needs newer LinkPlay firmware; VERIFY on the bench and switch if it works).
    String list = shantyman::makeM3u(tracks, r.start).c_str();
    char tok[17];
    snprintf(tok, sizeof tok, "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    {
      Guard g;
      m3u = list;
      m3uToken = tok;
    }
    String url = web::selfUrl("/api/lib/queue.m3u?q=" + String(tok));
    net::post(net::JobType::Raw, (String("setPlayerCmd:m3u:play:") + shantyman::urlEncode(url.c_str()).c_str()).c_str());
    pendingSource = (int8_t)Source::Network;
  }
  Guard g;
  error = ok ? "" : "Couldn't load that album from the server.";
}

// ------------------------------------------------------------------ USB (the WiiM's drive)

static String hexOr(JsonVariantConst v) {
  String s = v | "";
  if (s.isEmpty() || s.equalsIgnoreCase("unknown")) return "";
  String d = shantyman::hexDecode(s.c_str()).c_str();
  return d.equalsIgnoreCase("unknown") ? "" : d;
}

static uint32_t parseLen(const String& s) {
  if (s.indexOf(':') >= 0) return shantyman::parseDuration(s.c_str());
  return (uint32_t)s.toInt();  // documented as ms
}

// The background check: finds servers without disturbing what the app is showing (a browse
// refers to servers by position, so the list is only replaced while the app is on the list).
static void doProbeServers() {
  std::vector<Server> found = findServers();
  foundServers = (int16_t)found.size();
  Guard g;
  if (view.isEmpty() || view == "servers") servers = found;
}

// Is there a USB drive with music in the WiiM? Reads only the start of the answer: a big drive's
// whole file list isn't needed to know it's there.
static void doProbeUsb() {
  String host = net::ampHost();
  if (host.isEmpty()) return;
  WiFiClientSecure tls;
  tls.setInsecure();  // self-signed certs on LinkPlay devices; LAN only
  HTTPClient http;
  http.setTimeout(3000);
  if (!http.begin(tls, "https://" + host + "/httpapi.asp?command=getLocalPlayList")) return;
  int8_t got = -1;
  if (http.GET() == 200) {
    char buf[96];
    WiFiClient* s = http.getStreamPtr();
    size_t n = 0;
    uint32_t t0 = millis();
    while (s && n < sizeof buf - 1 && millis() - t0 < 2000) {
      int c = s->read();
      if (c < 0) { if (!s->connected()) break; delay(5); continue; }
      buf[n++] = (char)c;
    }
    buf[n] = 0;
    String head(buf);
    if (head.indexOf("no music") >= 0 || head.indexOf("unknown") >= 0) got = 0;
    else if (head.indexOf("locallist") >= 0 || head.indexOf("num") >= 0) got = 1;
  }
  http.end();
  if (got < 0) return;  // couldn't tell: keep what we knew
  foundUsb = got;
  if (got == 1 && playUsbIfFound) pendingSource = (int8_t)Source::Usb;
  playUsbIfFound = false;
}

static void doUsbList() {
  String host = net::ampHost(), body;
  std::vector<UsbTrack> list;
  String err;
  if (!WiimClient::commandTo(host, "getLocalPlayList", &body)) err = "Couldn't reach the WiiM.";
  else if (body.indexOf("no music") >= 0) err = "No music on the USB drive (or no drive plugged in).";
  else {
    JsonDocument doc;
    if (deserializeJson(doc, body)) err = "The WiiM's file list didn't make sense.";
    else {
      for (JsonVariantConst f : doc["locallist"].as<JsonArrayConst>()) {
        UsbTrack t;
        t.file = shantyman::hexDecode((const char*)(f["file"] | "")).c_str();
        list.push_back(t);
      }
      // Titles in batches of 10. VERIFY: getFileInfo field names on the Amp Pro.
      for (size_t i = 0; i < list.size(); i += 10) {
        int n = min((size_t)10, list.size() - i);
        String info;
        if (!WiimClient::commandTo(host, "getFileInfo:" + String(i + 1) + ":" + String(n), &info)) break;
        JsonDocument d;
        if (deserializeJson(d, info)) break;
        auto apply = [&](JsonVariantConst o, size_t k) {
          if (k >= list.size()) return;
          list[k].title = hexOr(o["Title"]);
          list[k].artist = hexOr(o["Artist"]);
          list[k].album = hexOr(o["Album"]);
          list[k].durMs = parseLen(o["totlen"] | "");
        };
        if (d["infolist"].is<JsonArrayConst>()) {
          size_t k = i;
          for (JsonVariantConst o : d["infolist"].as<JsonArrayConst>()) apply(o, k++);
        } else {
          apply(d.as<JsonVariantConst>(), i);
        }
      }
      // Fill gaps from the path: /media/sda1/Artist/Album/03 Song.mp3
      for (auto& t : list) {
        int slash = t.file.lastIndexOf('/');
        String name = t.file.substring(slash + 1);
        int dot = name.lastIndexOf('.');
        if (dot > 0) name = name.substring(0, dot);
        if (t.title.isEmpty()) t.title = name;
        if (t.album.isEmpty() && slash > 0) {
          String dir = t.file.substring(0, slash);
          t.album = dir.substring(dir.lastIndexOf('/') + 1);
        }
      }
    }
  }
  Guard g;
  usb = list;
  view = "usb";
  error = err;
}

static void doPlayUsb(const Req& r) {
  net::post(net::JobType::Raw, ("setPlayerCmd:playLocalList:" + String(r.start)).c_str());
  pendingSource = (int8_t)Source::Usb;
}

// ------------------------------------------------------------------ task / requests

static void task(void*) {
  Req r;
  for (;;) {
    if (xQueueReceive(queue, &r, portMAX_DELAY) != pdTRUE) continue;
    {
      Guard g;
      busy = true;
      if (r.op == Op::Discover) discovering = true;
    }
    switch (r.op) {
      case Op::Discover: doDiscover(); break;
      case Op::Browse: doBrowse(r); break;
      case Op::UsbList: doUsbList(); break;
      case Op::PlayDlna: doPlayDlna(r); break;
      case Op::PlayUsb: doPlayUsb(r); break;
      case Op::ProbeServers: doProbeServers(); break;
      case Op::ProbeUsb: doProbeUsb(); break;
    }
    Guard g;
    answered = r.seq;
    busy = uxQueueMessagesWaiting(queue) > 0;
    discovering = false;
  }
}

static uint32_t post(Op op, int server, const String& id, uint32_t start) {
  if (id.length() >= sizeof(Req::id)) return 0;  // longer than we can carry: refuse rather than truncate
  Req r{};
  r.op = op;
  r.server = server;
  r.start = start;
  strlcpy(r.id, id.c_str(), sizeof r.id);
  {
    Guard g;
    r.seq = nextSeq++;
    busy = true;
  }
  return xQueueSend(queue, &r, 0) == pdTRUE ? r.seq : 0;
}

void begin() {
  lock = xSemaphoreCreateMutex();
  mem::mustStart(lock, "library (lock)");
  loadManual();
  queue = xQueueCreate(4, sizeof(Req));
  mem::mustStart(queue, "library (queue)");
  mem::mustStart(xTaskCreatePinnedToCore(task, "library", 12288, nullptr, 1, nullptr, 0) == pdPASS, "library (task)");
}

uint32_t discover() { return post(Op::Discover, -1, "", 0); }
uint32_t addServer(const String& addr) {
  String a = addr;
  a.trim();
  if (a.isEmpty() || a.length() > 120 || a.indexOf(',') >= 0) return 0;
  {
    Guard g;
    bool have = false;
    for (auto& m : manual) have |= m == a;
    if (!have && manual.size() < 8) manual.push_back(a);
    saveManual();
  }
  return discover();
}
uint32_t removeServer(const String& addr) {
  {
    Guard g;
    for (size_t i = 0; i < manual.size(); i++)
      if (manual[i] == addr) { manual.erase(manual.begin() + i); break; }
    saveManual();
  }
  return discover();
}
uint32_t browse(int server, const String& id, uint32_t start) { return post(Op::Browse, server, id, start); }
uint32_t usbList() { return post(Op::UsbList, -1, "", 0); }
uint32_t playDlna(int server, const String& id, uint32_t index) { return post(Op::PlayDlna, server, id, index); }
uint32_t playUsb(uint32_t index) { return post(Op::PlayUsb, -1, "", index); }
void checkUsb(bool thenPlay) {
  if (thenPlay) playUsbIfFound = true;
  post(Op::ProbeUsb, -1, "", 0);
}
void checkServers() { post(Op::ProbeServers, -1, "", 0); }

String queueM3u(const String& token) {
  Guard g;
  if (m3uToken.isEmpty() || token != m3uToken) return "";  // only the WiiM, with this queue's link
  return m3u;
}

// ------------------------------------------------------------------ announcements
// Media servers say when they appear (ssdp:alive) and go (ssdp:byebye) on the SSDP multicast
// group. Listening means a NAS or Plex coming online shows up straight away, and the WiiM's own
// server for its USB drive (it shares a scanned drive over DLNA) tells us when the drive goes in or
// out. Announcements can be lost, so the timed checks in loop() stay as the backup.
static WiFiUDP mc;
static bool mcOn = false;
static std::vector<std::string> knownUsn;  // servers heard (alive repeats every few minutes; act on news)
static std::string wiimUsn;                // the one on the WiiM's address: its USB drive
static uint32_t srvCheckDue = 0;           // a server came or went: look again shortly (bunched up)

static void listen() {
  if (!netlink::up()) { if (mcOn) { mc.stop(); mcOn = false; } return; }
  if (!mcOn) {
    mcOn = mc.beginMulticast(IPAddress(239, 255, 255, 250), 1900);
    if (!mcOn) return;
    log_i("library: listening for media servers");
  }
  std::unique_ptr<Scratch> buf;  // only once something has arrived: this runs every loop
  for (int k = 0; k < 4; k++) {  // a few per pass; the rest wait for the next loop
    int n = mc.parsePacket();
    if (n <= 0) break;
    if (!buf) buf.reset(new (std::nothrow) Scratch(1024));
    if (!buf || !buf->ok()) break;
    n = mc.read(buf->data(), buf->size() - 1);
    if (n <= 0) continue;
    buf->chars()[n] = 0;
    shantyman::SsdpNotify a = shantyman::parseSsdpNotify(buf->chars());
    if (!a.ok) continue;
    bool known = false;
    for (size_t i = 0; i < knownUsn.size(); i++)
      if (knownUsn[i] == a.usn) {
        known = true;
        if (!a.alive) knownUsn.erase(knownUsn.begin() + i);
        break;
      }
    String amp = net::ampHost();
    bool fromWiim = a.alive ? (amp.length() && a.host == amp.c_str()) : a.usn == wiimUsn;
    if (a.alive && known) continue;  // the usual reminder: nothing new
    if (!a.alive && !known && !fromWiim) continue;
    if (a.alive && knownUsn.size() < 32) knownUsn.push_back(a.usn);
    log_i("library: %s %s %s", a.usn.c_str(), a.alive ? "appeared" : "went", fromWiim ? "(WiiM USB)" : "");
    if (fromWiim) {
      if (a.alive) { wiimUsn = a.usn; checkUsb(false); }  // confirm there's music on it
      else foundUsb = 0;
    }
    srvCheckDue = millis() + 3000;  // give a server a moment to answer; bunches several together
  }
}

void loop() {
  listen();
  if (srvCheckDue && (int32_t)(millis() - srvCheckDue) >= 0) { srvCheckDue = 0; checkServers(); }

  // Keep an eye on what comes and goes: the USB drive every 10 minutes and media servers every
  // 10 while the radio is on, both soon after it's switched on, and the servers once at start-up.
  static uint32_t lastUsb = 0, lastSrv = 0;
  static bool wasOn = false, booted = false;
  uint32_t now = millis();
  bool on = state.power;
  if (netlink::up()) {
    if (on && !wasOn) { lastUsb = now - 595000; lastSrv = now - 595000; }  // ~5 s after switching on
    if (on && now - lastUsb > 600000) { lastUsb = now; checkUsb(false); }
    if ((on || !booted) && now - lastSrv > 600000) { lastSrv = now; booted = true; checkServers(); }
    if (!booted && now > 20000) { booted = true; lastSrv = now; checkServers(); }
  }
  wasOn = on;

  int8_t u = foundUsb;
  if (u >= 0 && (uint8_t)(u + 1) != state.usbDrive) { state.usbDrive = u + 1; touchState(false); }
  int16_t sv = foundServers;
  if (sv >= 0 && sv != state.mediaServers) { state.mediaServers = sv; touchState(false); }

  int8_t s = pendingSource;
  if (s < 0) return;
  pendingSource = -1;
  if ((Source)s == Source::Usb && state.source != Source::Usb) {  // a drive turned up after USB was picked
    cmd::selectSource(Source::Usb);
    return;
  }
  state.source = (Source)s;
  touchState(false);
}

void toJson(JsonObject o) {
  Guard g;
  o["answered"] = answered;
  o["busy"] = busy;
  o["discovering"] = discovering;
  o["error"] = error;
  o["view"] = view;
  JsonArray mv = o["manual"].to<JsonArray>();
  for (auto& m : manual) mv.add(m);
  JsonArray sv = o["servers"].to<JsonArray>();
  for (auto& s : servers) {
    JsonObject x = sv.add<JsonObject>();
    x["name"] = s.name;
    x["kind"] = s.kind;
  }
  if (view == "browse") {
    o["server"] = viewServer;
    o["id"] = viewId;
    o["start"] = viewStart;
    o["total"] = viewTotal;
    JsonArray es = o["entries"].to<JsonArray>();
    for (auto& e : entries) {
      JsonObject x = es.add<JsonObject>();
      x["c"] = e.container;
      x["id"] = e.id;
      x["t"] = e.title;
      if (!e.artist.empty()) x["a"] = e.artist;
      if (!e.album.empty()) x["al"] = e.album;
      if (!e.art.empty()) x["art"] = e.art;
      if (e.durMs) x["d"] = e.durMs;
      if (e.children >= 0) x["n"] = e.children;
    }
  } else if (view == "usb") {
    JsonArray us = o["tracks"].to<JsonArray>();
    for (auto& t : usb) {
      JsonObject x = us.add<JsonObject>();
      x["t"] = t.title;
      if (!t.artist.isEmpty()) x["a"] = t.artist;
      if (!t.album.isEmpty()) x["al"] = t.album;
      if (t.durMs) x["d"] = t.durMs;
    }
  }
}

}  // namespace library
