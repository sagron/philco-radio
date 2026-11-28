#include "net_task.h"

#include <HTTPClient.h>
#include <WiFi.h>

#include <atomic>

#include "config.h"
#include "radio_browser.h"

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
static volatile bool polling = false;
static std::atomic<bool> inetOk{true};    // assume up until a check says otherwise
static std::atomic<bool> inetCheckSoon{true};

static void applyVolume() {
  int v = pendingVolume;
  if (v >= 0) {
    pendingVolume = -1;
    wiim.setVolume(v);
  }
}

// Something newer is waiting: a new station, static, stop...
static bool superseded() { return playPending || uxQueueMessagesWaiting(queue) > 0; }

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

static void runPlay(PlayRequest r) {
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
  if (n == 0) searchMore();

  for (int i = 0; i < n || (!searched && (searchMore(), i < n)); i++) {
    if (superseded()) return;
    if (!wiim.playUrl(cand[i])) continue;
    int w = waitPlaying(12000);
    if (w < 0) return;  // a newer request took over; no result for this one
    if (w == 1) {
      setResult(true, i > 0, name, cand[i]);
      return;
    }
    log_w("Stream didn't start: %s", cand[i].c_str());  // next candidate (search adds more)
  }
  setResult(false, false, name, "");
  inetCheckSoon = true;  // was it the stream, or the internet?
}

static void runJob(const Job& j) {
  switch (j.type) {
    case JobType::PlayStation: break;  // handled through pendingPlay
    case JobType::PlayUrl: wiim.playUrl(j.s); break;
    case JobType::SwitchMode: wiim.switchMode(j.s); break;
    case JobType::Stop: wiim.stop(); break;
    case JobType::Next: wiim.next(); break;
    case JobType::Prev: wiim.prev(); break;
    case JobType::Mute: wiim.setMute(j.n != 0); break;
    case JobType::Treble: wiim.setTreble((int8_t)j.n); break;
    case JobType::Bass: wiim.setBass((int8_t)j.n); break;
    case JobType::Sub: wiim.setSubEnabled(j.n != 0); break;
    case JobType::PairBluetooth: wiim.startBluetoothPairing(); break;
    case JobType::SetHost: wiim.begin(j.s); break;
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
    if (WiFi.status() != WL_CONNECTED) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    applyVolume();
    if (xQueueReceive(queue, &j, pdMS_TO_TICKS(50)) == pdTRUE) runJob(j);
    applyVolume();

    if (playPending) {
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

    if (polling && millis() - lastPoll >= WIIM_POLL_MS) {
      lastPoll = millis();
      WiimStatus s;
      wiim.getStatus(s);
      Guard g;
      status = s;
    }
  }
}

void begin(const char* host) {
  wiim.begin(host);
  lock = xSemaphoreCreateMutex();
  queue = xQueueCreate(8, sizeof(Job));
  xTaskCreatePinnedToCore(task, "net", 12288, nullptr, 1, nullptr, 0);
}

bool post(JobType type, const char* s, int32_t n) {
  Job j{};
  j.type = type;
  j.n = n;
  strlcpy(j.s, s ? s : "", sizeof j.s);
  if (type == JobType::PlayUrl || type == JobType::Stop || type == JobType::SwitchMode) playPending = false;
  return xQueueSend(queue, &j, 0) == pdTRUE;
}

bool play(const PlayRequest& r) {
  Guard g;
  pendingPlay = r;
  playPending = true;
  return true;
}

void setHost(const char* host) { post(JobType::SetHost, host); }
void setVolume(int v) { pendingVolume = constrain(v, 0, 100); }
void setPolling(bool on) { polling = on; }
bool internetOk() { return inetOk; }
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
