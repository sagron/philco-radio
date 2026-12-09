#include "logbuf.h"

#include <WiFi.h>
#include <esp_cpu.h>
#include <esp_log.h>
#include <esp_system.h>
#include <time.h>

#include <vector>

#include "config.h"
#include "netlink.h"
#include "mem.h"

namespace logbuf {

static constexpr int LINES = 300;
static String* ring = nullptr;
static int head = 0, count = 0;
static SemaphoreHandle_t mu = nullptr;  // a log line is dropped rather than waited for
static vprintf_like_t serialOut = nullptr;

void add(const char* line) {
  if (!ring || xPortInIsrContext()) return;
  char stamp[24];
  time_t t = time(nullptr);
  if (t > 1700000000) {
    struct tm lt;
    localtime_r(&t, &lt);
    strftime(stamp, sizeof stamp, "%m-%d %H:%M:%S ", &lt);
  } else snprintf(stamp, sizeof stamp, "+%lus ", (unsigned long)(millis() / 1000));
  String s = String(stamp) + line;
  s.trim();
  if (!s.length()) return;
  if (xPortInIsrContext() || xSemaphoreTake(mu, pdMS_TO_TICKS(5)) != pdTRUE) return;
  ring[head] = s;
  head = (head + 1) % LINES;
  if (count < LINES) count++;
  xSemaphoreGive(mu);
}

// The copy for the app's log view needs about 1.5 kB of the logging task's stack (the line, its
// formatting, the time stamp): a task short of that just logs to serial, not overflows.
static void __attribute__((noinline)) keepLine(const char* fmt, va_list args) {
  char line[256];
  va_list copy;
  va_copy(copy, args);
  vsnprintf(line, sizeof line, fmt, copy);
  va_end(copy);
  add(line);
}

static int hook(const char* fmt, va_list args) {
  if (!xPortInIsrContext()) {
    // Room left on this task's stack right now (it grows down toward its start).
    uintptr_t sp = (uintptr_t)esp_cpu_get_sp(), base = (uintptr_t)pxTaskGetStackStart(nullptr);
    if (sp > base && sp - base > 2048) keepLine(fmt, args);
  }
  return serialOut ? serialOut(fmt, args) : vprintf(fmt, args);
}

void begin() {
  if (ring) return;
  mem::mustStart(mu = xSemaphoreCreateMutex(), "log (lock)");
  ring = new (std::nothrow) String[LINES];  // without it the app's log view is empty; the serial log goes on
  serialOut = esp_log_set_vprintf(hook);
  esp_log_level_set("*", ESP_LOG_INFO);
}

void linesJson(JsonArray out) {
  if (!ring) return;
  std::vector<String> copy;
  if (xSemaphoreTake(mu, pdMS_TO_TICKS(200)) != pdTRUE) return;
  int n = count, start = (head - count + LINES) % LINES;
  copy.reserve(n);
  for (int i = 0; i < n; i++) copy.push_back(ring[(start + i) % LINES]);
  xSemaphoreGive(mu);
  for (auto& s : copy) out.add(s);
}

static const char* resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "restarted by the firmware";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog (hang)";
    case ESP_RST_BROWNOUT: return "power dipped (brownout)";
    case ESP_RST_DEEPSLEEP: return "woke from sleep";
    default: return "other";
  }
}

void diagJson(JsonObject o) {
  o["version"] = FW_VERSION;
  o["uptime"] = (uint32_t)(millis() / 1000);
  o["reset"] = resetReason();
  o["heapFree"] = (uint32_t)ESP.getFreeHeap();
  o["heapMin"] = (uint32_t)ESP.getMinFreeHeap();
  o["psramFree"] = (uint32_t)ESP.getFreePsram();
  o["psramSize"] = (uint32_t)ESP.getPsramSize();
  o["rssi"] = WiFi.isConnected() ? WiFi.RSSI() : 0;
  o["ssid"] = WiFi.isConnected() ? WiFi.SSID() : String("");
  o["ip"] = netlink::ip().toString();
  o["link"] = netlink::kind();
  o["chip"] = ESP.getChipModel();
  o["time"] = (uint32_t)time(nullptr);
}

}  // namespace logbuf
