#include "library.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiUdp.h>

#include <vector>

#include "app_state.h"
#include "net_task.h"
#include "upnp.h"
#include "url_util.h"
#include "wiim_client.h"

namespace library {

using philco::LibEntry;

enum class Op : uint8_t { Discover, Browse, UsbList, PlayDlna, PlayUsb };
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

// ------------------------------------------------------------------ DLNA

static void doDiscover() {
  std::vector<String> locations;
  WiFiUDP udp;
  if (udp.begin(50000 + (esp_random() % 1000))) {
    std::string msg = philco::ssdpSearch();
    for (int k = 0; k < 2; k++) {  // twice: UDP gets lost
      udp.beginPacket(IPAddress(239, 255, 255, 250), 1900);
      udp.write((const uint8_t*)msg.data(), msg.size());
      udp.endPacket();
      delay(100);
    }
    uint32_t t0 = millis();
    char buf[1024];
    while (millis() - t0 < 3000) {
      int n = udp.parsePacket();
      if (n <= 0) {
        delay(20);
        continue;
      }
      n = udp.read(buf, sizeof buf - 1);
      if (n <= 0) continue;
      buf[n] = 0;
      String loc = philco::ssdpLocation(buf).c_str();
      if (loc.isEmpty()) continue;
      bool dup = false;
      for (auto& l : locations) dup |= l == loc;
      if (!dup) locations.push_back(loc);
    }
    udp.stop();
  }
  std::vector<Server> found;
  for (auto& loc : locations) {
    HTTPClient http;
    http.setTimeout(3000);
    if (!http.begin(loc)) continue;
    if (http.GET() == 200) {
      philco::MediaServer ms;
      if (philco::parseMediaServer(http.getString().c_str(), loc.c_str(), ms)) {
        bool dup = false;
        for (auto& s : found) dup |= s.controlUrl == ms.controlUrl.c_str();
        if (!dup) found.push_back({ms.name.c_str(), "dlna", ms.controlUrl.c_str()});
      }
    }
    http.end();
  }
  log_i("library: %u media server(s)", (unsigned)found.size());
  Guard g;
  servers = found;
  view = "servers";
  error = found.empty() ? "No media servers found. In Plex, turn on Settings → DLNA → Enable the DLNA server." : "";
}

static bool browseOnce(const String& controlUrl, const String& id, uint32_t start, uint32_t count, philco::BrowseResult& out) {
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(controlUrl)) return false;
  http.addHeader("Content-Type", "text/xml; charset=\"utf-8\"");
  http.addHeader("SOAPACTION", philco::BROWSE_ACTION);
  int code = http.POST(String(philco::browseRequest(id.c_str(), start, count).c_str()));
  if (code == 200) out = philco::parseBrowse(http.getString().c_str());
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
  philco::BrowseResult b;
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
    philco::BrowseResult b;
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
    String list = philco::makeM3u(tracks, r.start).c_str();
    {
      Guard g;
      m3u = list;
    }
    String url = "http://" + WiFi.localIP().toString() + "/api/lib/queue.m3u?q=" + String(r.seq);
    net::post(net::JobType::Raw, (String("setPlayerCmd:m3u:play:") + philco::urlEncode(url.c_str()).c_str()).c_str());
    state.source = Source::Network;
    touchState(false);
  }
  Guard g;
  error = ok ? "" : "Couldn't load that album from the server.";
}

// ------------------------------------------------------------------ USB (the WiiM's drive)

static String hexOr(JsonVariantConst v) {
  String s = v | "";
  if (s.isEmpty() || s.equalsIgnoreCase("unknown")) return "";
  String d = philco::hexDecode(s.c_str()).c_str();
  return d.equalsIgnoreCase("unknown") ? "" : d;
}

static uint32_t parseLen(const String& s) {
  if (s.indexOf(':') >= 0) return philco::parseDuration(s.c_str());
  return (uint32_t)s.toInt();  // documented as ms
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
        t.file = philco::hexDecode((const char*)(f["file"] | "")).c_str();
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
  state.source = Source::Usb;
  touchState(false);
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
    }
    Guard g;
    answered = r.seq;
    busy = uxQueueMessagesWaiting(queue) > 0;
    discovering = false;
  }
}

static uint32_t post(Op op, int server, const String& id, uint32_t start) {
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
  queue = xQueueCreate(4, sizeof(Req));
  xTaskCreatePinnedToCore(task, "library", 12288, nullptr, 1, nullptr, 0);
}

uint32_t discover() { return post(Op::Discover, -1, "", 0); }
uint32_t browse(int server, const String& id, uint32_t start) { return post(Op::Browse, server, id, start); }
uint32_t usbList() { return post(Op::UsbList, -1, "", 0); }
uint32_t playDlna(int server, const String& id, uint32_t index) { return post(Op::PlayDlna, server, id, index); }
uint32_t playUsb(uint32_t index) { return post(Op::PlayUsb, -1, "", index); }

String queueM3u() {
  Guard g;
  return m3u;
}

void toJson(JsonObject o) {
  Guard g;
  o["answered"] = answered;
  o["busy"] = busy;
  o["discovering"] = discovering;
  o["error"] = error;
  o["view"] = view;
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
