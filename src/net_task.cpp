#include "net_task.h"
#include "logbuf.h"

#include <ESPmDNS.h>
#include <lwip/sockets.h>
#include <fcntl.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>

#include <atomic>

#include "config.h"
#include <ArduinoJson.h>

#include "app_state.h"
#include "art.h"
#include "radio_browser.h"
#include "netconfig.h"
#include "subnets.h"
#include "netlink.h"
#include "power.h"
#include "mem.h"

namespace net {

struct Job {
  JobType type;
  int32_t n;
  char s[400];
};

static WiimClient wiim;
static QueueHandle_t queue;
// A mutex, not a spinlock: copying Strings allocates, which isn't allowed with interrupts off.
static SemaphoreHandle_t lock;
struct Guard {
  Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(lock); }
};
static WiimStatus status;
static PlayResult result;
static PlayRequest pendingPlay;           // latest request wins
static std::atomic<bool> playPending{false};
static volatile int pendingVolume = -1;
// A weather alert plays at its own volume; the listening volume is kept and comes back after.
static int alertVol = -1, listenVol = -1;
static std::atomic<bool> alertSilenced{false};
static volatile bool polling = false;
static volatile bool idleWatch = false;  // radio off: still look every few seconds, to wake for a cast
static volatile bool ampAway = false;    // a power cut: the WiiM is off (setAmpAway)
static std::atomic<bool> inetOk{true};    // assume up until a check says otherwise
static std::atomic<bool> inetCheckSoon{true};
static std::vector<Room> roomList;
static std::atomic<uint32_t> roomSeq{0};
static std::atomic<bool> roomBusy{false};
static std::vector<AmpCandidate> ampList;
static String ampHostNow, ampNameNow;
static const char* ampHowNow = "saved address";
static std::atomic<uint32_t> ampSeqN{0};
static std::atomic<bool> ampBusyN{false};
static std::atomic<bool> ampCheckSoon{true};  // at boot: confirm the saved address
static uint32_t ampBadSince = 0, lastAmpFind = 0;

static bool isIp(const String& h) {
  uint32_t ip;
  return shantyman::parseIPv4(h.c_str(), ip);
}

// getStatusEx -> uuid (MAC as a fallback) and DeviceName. VERIFY field names on the Amp Pro.
static bool identify(const String& host, AmpCandidate& out) {
  String st;
  if (!WiimClient::commandTo(host, "getStatusEx", &st)) return false;
  JsonDocument d;
  if (deserializeJson(d, st)) {  // something else answering on 443 (a printer, the router…)
    log_i("WiiM search: %s answers, but not as a player (%u bytes: %.40s)", host.c_str(), (unsigned)st.length(), st.c_str());
    return false;
  }
  out.ip = host;
  out.id = (const char*)(d["uuid"] | (const char*)(d["MAC"] | ""));
  out.name = (const char*)(d["DeviceName"] | (const char*)(d["ssid"] | ""));
  if (out.id.isEmpty() && out.name.isEmpty()) log_i("WiiM search: %s answers with no name or id", host.c_str());
  return !out.id.isEmpty() || !out.name.isEmpty();
}

// Not found: when to look again (0: not waiting), and how long the wait after that.
static uint32_t ampRetryAt = 0, ampRetryMs = 60000;

static void useAmp(const AmpCandidate& c, const char* how) {
  ampRetryAt = 0;
  ampRetryMs = 60000;
  String saved = netcfg::wiimHost();
  // A host name in Settings stays (DNS will follow the amp); an IP is replaced by the new one.
  if (saved.isEmpty() || (isIp(saved) && saved != c.ip)) netcfg::setWiimHost(c.ip);
  if (!c.id.isEmpty() && c.id != netcfg::wiimId()) netcfg::setWiimId(c.id);
  Guard g;
  wiim.begin(c.ip.c_str());
  ampHostNow = c.ip;
  ampNameNow = c.name;
  ampHowNow = how;
  ampBadSince = 0;
}

static void mdnsFind(std::vector<AmpCandidate>& out) {
  int n = MDNS.queryService("linkplay", "tcp");
  for (int i = 0; i < n && i < 16; i++) {
    String ip = MDNS.address(i).toString();
    if (ip == "0.0.0.0") continue;
    bool dup = false;
    for (const auto& c : out) dup |= c.ip == ip;
    AmpCandidate c;
    if (!dup && identify(ip, c)) out.push_back(c);
  }
}

// Which hosts in `s` accept a TCP connection on 443? Non-blocking connects, a few at a time, ~200 ms
// each round: about 17 s for a /24. Three at a time, not six: the whole radio has 16 sockets, the
// web server holds up to 10 of them, and six more at once left a phone's page loads with none.
static void sweep(const shantyman::Subnet& s, std::vector<String>& open) {
  constexpr int BATCH = 3;
  uint32_t self = (uint32_t)netlink::ip();  // network byte order
  for (uint32_t a = s.first(); a <= s.last() && a >= s.first();) {
    int fds[BATCH];
    uint32_t addrs[BATCH];
    int n = 0;
    for (; n < BATCH && a <= s.last() && a >= s.first(); a++) {
      if (htonl(a) == self) continue;
      int fd = socket(AF_INET, SOCK_STREAM, 0);
      if (fd < 0) {
        static uint32_t said = 0;
        if (millis() - said > 10000) {
          said = millis();
          log_w("WiiM search: no socket free (the radio's 16 are all in use): waiting");
        }
        break;
      }
      fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
      sockaddr_in sa{};
      sa.sin_family = AF_INET;
      sa.sin_port = htons(443);
      sa.sin_addr.s_addr = htonl(a);
      connect(fd, (sockaddr*)&sa, sizeof sa);
      fds[n] = fd;
      addrs[n++] = a;
    }
    if (!n) {
      vTaskDelay(pdMS_TO_TICKS(50));  // no sockets free right now
      continue;
    }
    uint32_t until = millis() + 200;
    bool done[BATCH] = {};
    int left = n;
    while (left && (int32_t)(until - millis()) > 0) {
      fd_set w;
      FD_ZERO(&w);
      int maxfd = -1;
      for (int i = 0; i < n; i++)
        if (!done[i]) {
          FD_SET(fds[i], &w);
          maxfd = std::max(maxfd, fds[i]);
        }
      timeval tv{0, 20000};
      if (select(maxfd + 1, nullptr, &w, nullptr, &tv) <= 0) continue;
      for (int i = 0; i < n; i++)
        if (!done[i] && FD_ISSET(fds[i], &w)) {
          done[i] = true;
          left--;
          int err = 1;
          socklen_t len = sizeof err;
          getsockopt(fds[i], SOL_SOCKET, SO_ERROR, &err, &len);
          if (!err) open.push_back(shantyman::formatIPv4(addrs[i]).c_str());
        }
    }
    for (int i = 0; i < n; i++) close(fds[i]);
  }
}

static std::vector<shantyman::Subnet> searchList() {
  std::vector<shantyman::Subnet> list;
  shantyman::parseSubnets(netcfg::wiimSubnets().c_str(), list);  // checked when saved
  shantyman::Subnet own = shantyman::ownSubnet(ntohl((uint32_t)netlink::ip()), ntohl((uint32_t)netlink::mask()));
  list.push_back(own);
  // The amp's last known address, on another VLAN: a new DHCP lease usually stays in its /24, so
  // search that too without it having to be listed in Settings.
  for (const String& h : {netcfg::wiimHost(), ampHostNow}) {
    uint32_t a;
    if (!isIp(h) || !shantyman::parseIPv4(h.c_str(), a)) continue;
    shantyman::Subnet s;
    s.net = a & 0xFFFFFF00u;
    s.prefix = 24;
    bool have = false;
    for (const auto& x : list) have |= a >= x.first() && a <= x.last();
    if (!have) list.push_back(s);
  }
  return list;
}

// Every player we can reach. stopAtId: return as soon as that uuid turns up.
static std::vector<AmpCandidate> findAll(const String& stopAtId, const char** how) {
  std::vector<AmpCandidate> found;
  // The amp that's playing now is listed even if it's slow to answer this once: its last status
  // came back, so it's there.
  {
    AmpCandidate now;
    bool live;
    {
      Guard g;
      live = status.valid && ampHostNow.length();
      now.ip = ampHostNow;
      now.name = ampNameNow;
    }
    now.id = netcfg::wiimId();
    if (live) found.push_back(now);
  }
  // The amp in use (or saved) first: it's the one most likely there, and mDNS and the subnet
  // search can both miss it (another VLAN, a router that doesn't pass mDNS answers).
  for (const String& h : {ampHostNow, netcfg::wiimHost()}) {
    if (h.isEmpty()) continue;
    bool dup = false;
    for (const auto& c : found) dup |= c.ip == h;
    AmpCandidate c;
    if (!dup && identify(h, c)) found.push_back(c);
  }
  *how = "saved address";
  for (const auto& c : found)
    if (!stopAtId.isEmpty() && c.id == stopAtId) return found;
  mdnsFind(found);
  *how = "found automatically (mDNS)";
  for (const auto& c : found)
    if (!stopAtId.isEmpty() && c.id == stopAtId) return found;
  *how = "found automatically (subnet search)";
  for (const auto& s : searchList()) {
    std::vector<String> open;
    sweep(s, open);
    log_i("WiiM search: %s/%d: %u answering on 443", shantyman::formatIPv4(s.net).c_str(), s.prefix, (unsigned)open.size());
    for (const auto& ip : open) {
      bool dup = false;
      for (const auto& c : found) dup |= c.ip == ip;
      AmpCandidate c;
      if (dup || !identify(ip, c)) continue;
      found.push_back(c);
      if (!stopAtId.isEmpty() && c.id == stopAtId) return found;
    }
  }
  return found;
}

static void publishCandidates(const std::vector<AmpCandidate>& found) {
  {
    Guard g;
    ampList = found;
  }
  ampSeqN++;
}

// Is the amp where we left it? If not, look for it.
static void ensureAmp() {
  ampBusyN = true;
  ampSeqN++;
  String saved = netcfg::wiimHost(), id = netcfg::wiimId();
  AmpCandidate c;
  bool sameAmp = false;
  // A few tries: one slow answer (just after start, a busy moment on the Wi-Fi) mustn't lose an
  // amp that's right where we left it.
  bool answered = false;
  for (int i = 0; i < 3 && !saved.isEmpty() && !answered; i++) {
    if (i) vTaskDelay(pdMS_TO_TICKS(1000));
    answered = identify(saved, c);
  }
  if (answered) sameAmp = id.isEmpty() || c.id.isEmpty() || c.id == id;
  if (sameAmp) {
    useAmp(c, "saved address");
  } else {
    const char* how = "";
    auto found = findAll(id, &how);
    const AmpCandidate* pick = nullptr;
    for (const auto& f : found)
      if (!id.isEmpty() && f.id == id) pick = &f;
    if (!pick && id.isEmpty() && found.size() == 1) pick = &found[0];  // first setup, only one WiiM
    if (pick) {
      log_event("WiiM %s at %s (%s)", pick->name.c_str(), pick->ip.c_str(), how);
      useAmp(*pick, how);
    } else {
      log_w("WiiM not found (%u players seen); looking again in %u s", (unsigned)found.size(), (unsigned)(ampRetryMs / 1000));
      ampRetryAt = millis() + ampRetryMs;
      ampRetryMs = std::min<uint32_t>(ampRetryMs * 2, 5 * 60 * 1000);  // 1, 2, 4, then every 5 minutes
    }
    publishCandidates(found);
  }
  ampBusyN = false;
  ampSeqN++;
}

static std::vector<WiimPreset> presetList;
static std::atomic<uint32_t> presetSeq{0};
static std::atomic<bool> presetBusy{false};

// getPresetInfo (community-documented): {"preset_num":"12","preset_list":[{"number":1,
// "name":"...","source":"Pandora","url":"...","picurl":"..."}]}. VERIFY on the Amp Pro.
static void scanPresets() {
  presetBusy = true;
  std::vector<WiimPreset> found;
  String body;
  if (wiim.command("getPresetInfo", &body)) {
    JsonDocument filter;
    filter["preset_list"][0]["number"] = true;
    filter["preset_list"][0]["name"] = true;
    filter["preset_list"][0]["source"] = true;
    JsonDocument doc;
    if (!deserializeJson(doc, body, DeserializationOption::Filter(filter))) {
      int i = 0;
      for (JsonObject p : doc["preset_list"].as<JsonArray>()) {
        i++;
        WiimPreset w;
        JsonVariant n = p["number"];
        w.number = n.is<const char*>() ? atoi(n.as<const char*>()) : (n.is<int>() ? n.as<int>() : i);
        w.name = (const char*)(p["name"] | "");
        w.source = (const char*)(p["source"] | "");
        if (w.number > 0 && !w.name.isEmpty()) found.push_back(w);
      }
    }
  }
  {
    Guard g;
    presetList = found;
  }
  presetSeq++;
  presetBusy = false;
}

static void applyVolume() {
  if (ampAway) return;  // kept until it's back
  int v = pendingVolume;
  if (v >= 0) {
    pendingVolume = -1;
    listenVol = v;
    if (alertVol < 0) wiim.setVolume(v);  // during an alert it waits
  }
}

// Bumped by anything that changes what plays (a new station, static, stop, source change).
// Settings such as volume or balance don't interrupt a stream that's starting.
static std::atomic<uint32_t> playGen{0};
static uint32_t playStartGen = 0;
static bool superseded() { return playGen != playStartGen; }

static void setResult(bool ok, bool fallback, const String& name, const String& url) {
  Guard g;
  result.seq++;
  result.ok = ok;
  result.fallback = fallback;
  strlcpy(result.name, name.c_str(), sizeof result.name);
  strlcpy(result.url, url.c_str(), sizeof result.url);
}

// After a play command, wait for the WiiM to report "play". A dead stream ends in "stop"
// (or never gets past "load"). VERIFY the status strings and timings on the bench.
static int waitPlaying(uint32_t timeoutMs) {  // 1 = playing, 0 = failed, -1 = superseded
  uint32_t start = millis();
  while (millis() - start < timeoutMs) {
    for (int i = 0; i < 7; i++) {  // ~700 ms, still applying volume changes
      applyVolume();
      if (superseded()) return -1;
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    WiimStatus s;
    if (!wiim.getStatus(s)) continue;
    {
      Guard g;
      status = s;
    }
    if (s.status == "play") return 1;
    if (s.status == "stop" && millis() - start > 3000) return 0;
  }
  return 0;
}

static String playLogo;  // the playing station's logo from the directory (net task only)

static void runPlay(PlayRequest r) {
  playStartGen = playGen;
  playLogo = "";
  if (r.preset > 0) {
    bool ok = wiim.playPreset((uint8_t)r.preset) && waitPlaying(10000) == 1;
    setResult(ok, false, "", "");
    return;
  }
  // Candidate list, without duplicates.
  constexpr int MAX = 6;
  String cand[MAX];
  int n = 0;
  auto add = [&](const String& u) {
    if (u.isEmpty() || n >= MAX) return;
    for (int i = 0; i < n; i++)
      if (cand[i] == u) return;
    cand[n++] = u;
  };
  String name;
  add(r.url);
  add(r.lastGood);
  if (!r.rbUuid.isEmpty()) {
    String u;
    bool healthy = true;
    if (radiobrowser::resolve(r.rbUuid, u, name, healthy)) add(u);
  }
  if (superseded()) return;
  // Name search only if nothing else is known yet, or as fallbacks after a failure below.
  bool searched = false;
  auto searchMore = [&]() {
    if (searched || r.searchName.isEmpty()) return;
    searched = true;
    String urls[4], first;
    int k = radiobrowser::search(r.searchName, urls, 4, &first);
    if (name.isEmpty()) name = first;
    for (int i = 0; i < k; i++) add(urls[i]);
  };
  if (!r.searchTag.isEmpty()) {  // a genre: the most-listened working stations with that tag
    String urls[4], first;
    int k = radiobrowser::searchTag(r.searchTag, urls, 4, &first, r.tagSkip);
    if (name.isEmpty()) name = first;
    for (int i = 0; i < k; i++) add(urls[i]);
  }
  if (n == 0) searchMore();

  for (int i = 0; i < n || (!searched && (searchMore(), i < n)); i++) {
    if (superseded()) return;
    if (!wiim.playUrl(cand[i])) continue;
    int w = waitPlaying(12000);
    if (w < 0) return;  // a newer request took over; no result for this one
    if (w == 1) {
      playLogo = radiobrowser::logoFor(cand[i]);
      setResult(true, i > 0, name, cand[i]);
      return;
    }
    log_w("Stream didn't start: %s", cand[i].c_str());  // next candidate (search adds more)
  }
  setResult(false, false, name, "");
  inetCheckSoon = true;  // was it the stream, or the internet?
}

// The radio's WiiM as an IP address (multiroom commands need one).
static String wiimIp() {
  String h = wiim.host();
  IPAddress ip;
  if (ip.fromString(h)) return h;
  if (WiFi.hostByName(h.c_str(), ip)) return ip.toString();
  return "";
}

static void scanRooms() {
  roomBusy = true;
  std::vector<Room> found;
  String self = wiimIp();
  // Who is in our group now?
  String body;
  std::vector<String> grouped;
  if (wiim.command("multiroom:getSlaveList", &body)) {
    JsonDocument doc;
    if (!deserializeJson(doc, body))
      for (JsonObject s : doc["slave_list"].as<JsonArray>()) grouped.push_back((const char*)(s["ip"] | ""));
  }
  int n = MDNS.queryService("linkplay", "tcp");  // WiiM and other LinkPlay players
  for (int i = 0; i < n && i < 16; i++) {
    Room r;
    r.ip = MDNS.address(i).toString();
    if (r.ip == self || r.ip == "0.0.0.0") continue;
    r.name = MDNS.hostname(i);
    String st;  // friendlier name from the player itself
    if (WiimClient::commandTo(r.ip, "getStatusEx", &st)) {
      JsonDocument d;
      if (!deserializeJson(d, st) && d["DeviceName"].is<const char*>()) r.name = (const char*)d["DeviceName"];
    }
    for (const auto& g : grouped) r.grouped |= g == r.ip;
    found.push_back(r);
  }
  {
    Guard g;
    roomList = found;
  }
  roomSeq++;
  roomBusy = false;
}

// Room-system output: remember which hardware mode means "speakers" on this amp (read it
// before switching away), so switching back restores exactly that. VERIFY mode numbers.
static void setOutput(bool room) {
  constexpr int USB_OUT = 8;
  Preferences p;
  p.begin("wiimout", false);
  int cur = -1;
  wiim.getOutputMode(cur);
  if (room) {
    if (cur >= 0 && cur != USB_OUT) p.putInt("spk", cur);
    if (cur != USB_OUT) wiim.setOutputMode(USB_OUT);
  } else {
    int spk = p.getInt("spk", -1);
    if (spk >= 0 && cur != spk) wiim.setOutputMode(spk);
    else if (spk < 0) log_w("Speaker output mode unknown; set it once in the WiiM Home app");
  }
  p.end();
}

static std::atomic<int> clipJobs{0};  // Announce jobs queued or playing (announce::afterClips)

static void runJob(const Job& j) {
  switch (j.type) {
    case JobType::PlayStation: break;  // handled through pendingPlay
    case JobType::PlayUrl: wiim.playUrl(j.s); break;
    case JobType::SwitchMode: wiim.switchMode(j.s); break;
    case JobType::Stop: wiim.stop(); break;
    case JobType::Next: wiim.next(); break;
    case JobType::PlayPause: wiim.playPause(); break;
    case JobType::Prev: wiim.prev(); break;
    case JobType::Seek: wiim.seek((uint32_t)j.n); break;
    case JobType::HoldVolume:
      applyVolume();
      if (j.n >= 0) {
        alertSilenced = false;
        alertVol = j.n;
        wiim.setVolume(alertVol);
      } else {
        alertVol = -1;
        if (listenVol >= 0) wiim.setVolume(listenVol);
      }
      break;
    case JobType::AlertClip: {
      if (alertSilenced || !wiim.playUrl(j.s)) break;
      if (j.n) wiim.setMute(false);  // as Announce
      uint32_t start = millis();
      bool started = false;
      while (millis() - start < 15000 && !alertSilenced) {
        vTaskDelay(pdMS_TO_TICKS(250));
        WiimStatus s;
        if (!wiim.getStatus(s)) continue;
        if (s.status == "play") started = true;
        else if (started || millis() - start > 4000) break;  // finished (or never started)
      }
      if (alertSilenced) wiim.command("setPlayerCmd:stop");
      break;
    }
    case JobType::AwaitAudio: {
      uint32_t start = millis();
      while (!power::audioReady() && millis() - start < (uint32_t)j.n) vTaskDelay(pdMS_TO_TICKS(100));
      break;
    }
    case JobType::Mute: wiim.setMute(j.n != 0); break;
    case JobType::Treble: wiim.setTreble((int8_t)j.n); break;
    case JobType::Bass: wiim.setBass((int8_t)j.n); break;
    case JobType::Sub: wiim.setSubEnabled(j.n != 0); break;
    case JobType::PairBluetooth: wiim.startBluetoothPairing(); break;
    case JobType::SetHost: {
      {
        Guard g;
        wiim.begin(j.s);
      }
      AmpCandidate c;
      if (identify(j.s, c)) {  // learn the new amp's uuid (it's the one we follow from now on)
        if (!c.id.isEmpty()) netcfg::setWiimId(c.id);
        Guard g;
        ampHostNow = j.s;
        ampNameNow = c.name;
        ampHowNow = "set by you";
      } else {
        Guard g;
        ampHostNow = j.s;
        ampHowNow = "set by you (not answering)";
      }
      ampSeqN++;
      break;
    }
    case JobType::Raw: wiim.command(j.s); break;
    case JobType::PresetScan: scanPresets(); break;
    case JobType::AmpFind: {
      ampBusyN = true;
      ampSeqN++;
      log_event("WiiM search (Settings): searching");
      // Off Wi-Fi the search finds nothing: wait (up to a minute) for the link, and search again
      // if it dropped part way through.
      auto waitLink = [] {
        for (int i = 0; i < 60 && !netlink::up(); i++) vTaskDelay(pdMS_TO_TICKS(1000));
        return netlink::up();
      };
      const char* how = "";
      std::vector<AmpCandidate> found;
      for (int tries = 0; tries < 2 && waitLink(); tries++) {
        found = findAll("", &how);
        if (netlink::up()) break;
      }
      log_event("WiiM search (Settings): %u player(s)%s", (unsigned)found.size(), netlink::up() ? "" : ", off the network");
      for (const auto& c : found) log_event("WiiM search:   %s at %s", c.name.c_str(), c.ip.c_str());
      publishCandidates(found);
      ampBusyN = false;
      ampSeqN++;
      break;
    }
    case JobType::Announce: {
      // Play the clip and hold the queue until it ends, so the station or input that
      // follows doesn't cut it off. VERIFY the status strings on the bench.
      if (!wiim.playUrl(j.s)) break;
      // n = 1: what was playing was muted ahead of this (announce::speak); the clip has taken over
      // from it now, so unmute for the clip. VERIFY on the bench that none of the old stream or input
      // is heard, and that the clip's first word isn't clipped.
      if (j.n) wiim.setMute(false);
      uint32_t start = millis();
      bool started = false;
      while (millis() - start < 8000) {
        for (int i = 0; i < 3; i++) {
          applyVolume();
          vTaskDelay(pdMS_TO_TICKS(100));
        }
        WiimStatus s;
        if (!wiim.getStatus(s)) continue;
        if (s.status == "play") started = true;
        else if (started || millis() - start > 3000) break;  // finished (or never started)
      }
      break;
    }
    case JobType::Output: setOutput(j.n != 0); break;
    case JobType::RoomScan: scanRooms(); break;
    case JobType::RoomJoin: {
      String master = wiimIp();
      if (!master.isEmpty()) WiimClient::commandTo(j.s, "ConnectMasterAp:JoinGroupMaster:eth" + master + ":wifi0.0.0.0");
      vTaskDelay(pdMS_TO_TICKS(3000));  // joining takes a moment
      scanRooms();
      break;
    }
    case JobType::RoomLeave:
      wiim.command(String("multiroom:SlaveKickout:") + j.s);
      vTaskDelay(pdMS_TO_TICKS(1500));
      scanRooms();
      break;
  }
}

static void checkInternet() {
  HTTPClient http;
  http.setTimeout(4000);
  http.setConnectTimeout(4000);
  bool ok = false;
  if (http.begin(INTERNET_CHECK_URL)) {
    int code = http.GET();
    ok = code == 204 || code == 200;
    http.end();
  }
  if (ok != inetOk) log_i("Internet %s", ok ? "back" : "down");
  inetOk = ok;
}

static void task(void*) {
  uint32_t lastPoll = 0, lastInet = 0;
  Job j;
  for (;;) {
    if (!netlink::up()) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    applyVolume();
    if (xQueueReceive(queue, &j, pdMS_TO_TICKS(50)) == pdTRUE) {
      runJob(j);
      if (j.type == JobType::Announce) clipJobs--;
    }
    applyVolume();

    if (playPending && !uxQueueMessagesWaiting(queue)) {  // after anything queued ahead (clips)
      PlayRequest r;
      {
        Guard g;
        r = pendingPlay;
        playPending = false;
      }
      runPlay(r);
    }

    // Every minute (every 15 s while it's down, to notice it coming back quickly).
    uint32_t every = inetOk ? 60000 : 15000;
    if (inetCheckSoon || millis() - lastInet >= every) {
      inetCheckSoon = false;
      lastInet = millis();
      checkInternet();
    }

    if (ampAway) {  // a power cut: nothing to poll or look for, and nothing should play
      ampBadSince = 0;
      playPending = false;
      continue;
    }
    if ((polling || idleWatch) && millis() - lastPoll >= (polling ? WIIM_POLL_MS : 3000)) {
      lastPoll = millis();
      WiimStatus s;
      wiim.getStatus(s);
      // Time without Wi-Fi doesn't count against the amp: a dropout isn't the amp gone.
      if (s.valid || !netlink::up()) ampBadSince = 0;
      else if (!ampBadSince) ampBadSince = millis();
      // Album and artwork come from a second call, so only ask when the track changes.
      static String metaFor;
      static WiimStatus meta;
      if (s.valid && (s.title + s.artist) != metaFor) {
        metaFor = s.title + s.artist;
        meta.album = meta.art = "";
        wiim.getMeta(meta);
      }
      s.album = meta.album;
      // The track's own artwork, or for internet radio the station's logo; fetched by the radio
      // and served from its own address (art.h says why).
      if (s.valid) art::want(meta.art.length() ? meta.art : state.source == Source::Internet ? playLogo : String());
      s.art = art::pageUrl();
      Guard g;
      status = s;
    }

    // Amp gone quiet for 15 s (new DHCP lease, moved to another VLAN…): go and find it.
    bool retryDue = ampRetryAt && (int32_t)(millis() - ampRetryAt) >= 0;
    if (!netlink::up()) {
      // Searching now would find nothing and call the amp lost: wait for the link to come back.
    } else if (ampCheckSoon || retryDue || (ampBadSince && millis() - ampBadSince > 15000 && (!lastAmpFind || millis() - lastAmpFind > 60000))) {
      ampCheckSoon = false;
      ampRetryAt = 0;
      lastAmpFind = millis();
      ensureAmp();
    }
  }
}

void begin(const char* host) {
  wiim.begin(host);
  lock = xSemaphoreCreateMutex();
  mem::mustStart(lock, "network jobs (lock)");
  queue = xQueueCreate(24, sizeof(Job));  // room for an announcement's or alert's run of jobs
  mem::mustStart(queue, "network jobs (queue)");
  mem::mustStart(xTaskCreatePinnedToCore(task, "net", 12288, nullptr, 1, nullptr, 0) == pdPASS, "network jobs (task)");
}

bool post(JobType type, const char* s, int32_t n) {
  if (ampAway) return false;  // every job is for the WiiM, and it's off
  Job j{};
  j.type = type;
  j.n = n;
  if (s && strlen(s) >= sizeof j.s) {  // a cut-off address would play or send the wrong thing
    log_w("net: job %d text too long (%u), not sent", (int)type, (unsigned)strlen(s));
    return false;
  }
  strlcpy(j.s, s ? s : "", sizeof j.s);
  if (type == JobType::PlayUrl || type == JobType::Stop || type == JobType::SwitchMode || type == JobType::Announce) {
    playPending = false;
    playGen++;
  }
  if (type == JobType::RoomScan || type == JobType::RoomJoin || type == JobType::RoomLeave) roomBusy = true;
  if (type == JobType::PresetScan) presetBusy = true;
  if (type == JobType::AmpFind) ampBusyN = true;
  if (type == JobType::Announce) clipJobs++;
  if (xQueueSend(queue, &j, 0) == pdTRUE) return true;
  if (type == JobType::Announce) clipJobs--;
  return false;
}

bool clipsPending() { return clipJobs > 0; }

bool play(const PlayRequest& r) {
  if (ampAway) return false;
  Guard g;
  pendingPlay = r;
  playPending = true;
  playGen++;
  return true;
}

void setHost(const char* host) { post(JobType::SetHost, host); }
void setVolume(int v) { pendingVolume = constrain(v, 0, 100); }
void silenceAlert() { alertSilenced = true; }
void setPolling(bool on) { polling = on; }
void setIdleWatch(bool on) { idleWatch = on; }
void setAmpAway(bool away) {
  ampAway = away;
  if (away) {  // what it last said is stale now: nothing may act on it until it answers again
    Guard g;
    status.valid = false;
  }
}
bool internetOk() { return inetOk; }
uint32_t roomsSeq() { return roomSeq; }
bool roomsBusy() { return roomBusy; }
String ampHost() {
  Guard g;
  return ampHostNow.isEmpty() ? wiim.host() : ampHostNow;
}
String ampName() {
  Guard g;
  return ampNameNow;
}
const char* ampHow() { return ampHowNow; }
std::vector<AmpCandidate> ampCandidates() {
  Guard g;
  return ampList;
}
uint32_t ampSeq() { return ampSeqN; }
bool ampBusy() { return ampBusyN; }
uint32_t presetsSeq() { return presetSeq; }
bool presetsBusy() { return presetBusy; }
std::vector<WiimPreset> presets() {
  Guard g;
  return presetList;
}
std::vector<Room> rooms() {
  Guard g;
  return roomList;
}
void checkInternetSoon() { inetCheckSoon = true; }

WiimStatus lastStatus() {
  Guard g;
  return status;
}

PlayResult lastPlay() {
  Guard g;
  return result;
}

}  // namespace net
