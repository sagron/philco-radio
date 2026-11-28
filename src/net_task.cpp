#include "net_task.h"

#include <WiFi.h>

#include "config.h"
#include "radio_browser.h"

namespace net {

struct Job {
  JobType type;
  int32_t n;
  char s[400];
  char s2[400];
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
static PlayResult play;
static volatile int pendingVolume = -1;
static volatile bool polling = false;

static void setPlay(bool ok, const char* name) {
  Guard g;
  play.seq++;
  play.ok = ok;
  strlcpy(play.name, name ? name : "", sizeof play.name);
}

static void runJob(const Job& j) {
  switch (j.type) {
    case JobType::PlayStation: {
      if (j.n > 0) {
        setPlay(wiim.playPreset((uint8_t)j.n), "");
        break;
      }
      String url = j.s2, name;
      bool healthy = true;
      if (strlen(j.s)) {
        String resolved;
        bool found = strncmp(j.s, "name:", 5) == 0
                         ? radiobrowser::searchByName(j.s + 5, resolved, name, healthy)
                         : radiobrowser::resolve(j.s, resolved, name, healthy);
        if (found) url = resolved;
      }
      if (url.isEmpty()) {
        setPlay(false, name.c_str());
        break;
      }
      setPlay(wiim.playUrl(url) && healthy, name.c_str());
      break;
    }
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

static void task(void*) {
  uint32_t lastPoll = 0;
  Job j;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (xQueueReceive(queue, &j, pdMS_TO_TICKS(50)) == pdTRUE) runJob(j);

    int v = pendingVolume;
    if (v >= 0) {
      pendingVolume = -1;
      wiim.setVolume(v);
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

bool post(JobType type, const char* s, int32_t n, const char* s2) {
  Job j{};
  j.type = type;
  j.n = n;
  strlcpy(j.s, s ? s : "", sizeof j.s);
  strlcpy(j.s2, s2 ? s2 : "", sizeof j.s2);
  return xQueueSend(queue, &j, 0) == pdTRUE;
}

void setHost(const char* host) { post(JobType::SetHost, host); }

void setVolume(int v) { pendingVolume = constrain(v, 0, 100); }
void setPolling(bool on) { polling = on; }

WiimStatus lastStatus() {
  Guard g;
  return status;
}

PlayResult lastPlay() {
  Guard g;
  return play;
}

}  // namespace net
