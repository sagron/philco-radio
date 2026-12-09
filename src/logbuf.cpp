#include "logbuf.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_cpu.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_system.h>
#include <time.h>

#include <atomic>
#include <cstring>
#include <memory>

#include "config.h"
#include "mem.h"
#include "netlink.h"
#include "sdcard.h"

namespace logbuf {

// One fixed block in PSRAM, made once: 300 lines of up to 199 characters each (longer ones are
// cut). It never grows and never takes the chip's own RAM (the Wi-Fi link needs that). It starts
// afresh at each restart; the copy on the SD card (below), if turned on, doesn't.
static constexpr int LINES = 300, LEN = 200;
static char* ring = nullptr;  // LINES slots of LEN bytes, each NUL-terminated
static int head = 0, count = 0;
static SemaphoreHandle_t mu = nullptr;  // a log line is dropped rather than waited for

// ---- Settings (admins, Diagnostics). Kept in NVS ("log"); a restart keeps them.
static std::atomic<uint8_t> level{(uint8_t)Level::Warn};
static std::atomic<bool> sdOn{false};
static std::atomic<uint32_t> sdMB{16};
static constexpr uint32_t SD_MB_MIN = 1, SD_MB_MAX = 1024;

// ---- The SD card copy: lines wait here (PSRAM) and a task appends them every few seconds, so
// the card sees a few writes a minute, not one per line. If it fills (no card, or a burst), new
// lines are counted and dropped; the in-memory log above still has them.
static constexpr size_t PEND = 32 * 1024;
static char* pend = nullptr;
static size_t pendLen = 0;
static uint32_t dropped = 0;
static TaskHandle_t writer = nullptr;
static constexpr int FILES = 4;  // /logs/log-1.txt (newest) … log-4.txt (oldest), each a quarter of the limit
static std::atomic<uint32_t> sdUsed{0};
static std::atomic<uint8_t> sdState{0};  // 0 off, 1 writing, 2 waiting for a card, 3 card error

static const char* filePath(int i) {
  static const char* names[FILES] = {"/logs/log-1.txt", "/logs/log-2.txt", "/logs/log-3.txt", "/logs/log-4.txt"};
  return names[i - 1];
}

// ---- Repeats. A line seen again within 10 minutes (the same text, the time stamp aside) isn't
// kept again: a switched-off speaker retried every few seconds would otherwise fill the log and
// the card with the same three lines. When it comes back after that, or drops out of the table,
// one line says how many times it repeated. (Serial still shows every line.)
static constexpr int SEEN = 16;
static constexpr uint32_t REPEAT_MS = 10 * 60 * 1000;
struct Seen {
  uint32_t hash = 0, shownAt = 0, usedAt = 0, repeats = 0;
  char text[64] = "";  // the start of it, for the summary line
};
static Seen seen[SEEN];  // under mu

static const char* textOf(const char* line) {  // "W (15331) ARDUINO: msg" -> "ARDUINO: msg"
  if (line[0] && line[1] == ' ' && line[2] == '(') {
    const char* e = strstr(line, ") ");
    if (e) return e + 2;
  }
  return line;
}

static void store(const char* line);

void add(const char* line) {
  if (!ring || xPortInIsrContext() || !line) return;
  const char* t = textOf(line);
  uint32_t h = 2166136261u;  // FNV-1a over the text, ending spaces and line breaks aside
  size_t n = strlen(t);
  while (n && (t[n - 1] == '\n' || t[n - 1] == '\r' || t[n - 1] == ' ')) n--;
  for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)t[i]) * 16777619u;
  uint32_t now = millis();
  char summary[120] = "";
  if (xSemaphoreTake(mu, pdMS_TO_TICKS(5)) != pdTRUE) return;
  Seen* hit = nullptr;
  Seen* oldest = &seen[0];
  for (auto& x : seen) {
    if (x.hash == h && x.shownAt) hit = &x;
    if (x.usedAt < oldest->usedAt) oldest = &x;
  }
  bool keep = true;
  if (hit && now - hit->shownAt < REPEAT_MS) {
    hit->repeats++;
    hit->usedAt = now;
    keep = false;
  } else {
    Seen* slot = hit ? hit : oldest;
    if (slot->repeats)
      snprintf(summary, sizeof summary, "(repeated %u more times: %s)", (unsigned)slot->repeats, slot->text);
    slot->hash = h;
    slot->shownAt = slot->usedAt = now ? now : 1;
    slot->repeats = 0;
    snprintf(slot->text, sizeof slot->text, "%.*s", (int)n, t);
  }
  xSemaphoreGive(mu);
  if (summary[0]) store(summary);
  if (keep) store(line);
}

static void store(const char* line) {
  if (!ring || !line) return;
  while (*line == ' ' || *line == '\r' || *line == '\n') line++;
  size_t n = strlen(line);
  while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) n--;
  if (!n) return;
  char stamp[24];
  time_t t = time(nullptr);
  if (t > 1700000000) {
    struct tm lt;
    localtime_r(&t, &lt);
    strftime(stamp, sizeof stamp, "%m-%d %H:%M:%S ", &lt);
  } else snprintf(stamp, sizeof stamp, "+%lus ", (unsigned long)(millis() / 1000));
  if (xSemaphoreTake(mu, pdMS_TO_TICKS(5)) != pdTRUE) return;
  char* slot = ring + head * LEN;
  int len = snprintf(slot, LEN, "%s%.*s", stamp, (int)n, line);
  if (len >= LEN) len = LEN - 1;
  head = (head + 1) % LINES;
  if (count < LINES) count++;
  bool wake = false;
  if (pend && sdOn) {
    if (pendLen + len + 1 <= PEND) {
      memcpy(pend + pendLen, slot, len);
      pendLen += len;
      pend[pendLen++] = '\n';
      wake = pendLen > PEND / 2;
    } else dropped++;
  }
  xSemaphoreGive(mu);
  if (wake && writer) xTaskNotifyGive(writer);
}

static vprintf_like_t serialOut = nullptr;

// The copy for the app's log view needs about 1.5 kB of the logging task's stack (the line, its
// formatting, the time stamp): a task short of that just logs to serial, not overflows.
// A saved setting that was never saved is read as its default: the framework still reports each
// one as an error ("nvs_get_str len fail: name NOT_FOUND"), dozens at every start. Not kept or shown.
static bool harmless(const char* line) {
  return strstr(line, "NOT_FOUND") && (strstr(line, "nvs_get_") || strstr(line, "nvs_open failed"));
}

// False if the line is one to leave out altogether.
static bool __attribute__((noinline)) keepLine(const char* fmt, va_list args) {
  char line[256];
  va_list copy;
  va_copy(copy, args);
  vsnprintf(line, sizeof line, fmt, copy);
  va_end(copy);
  if (harmless(line)) return false;
  add(line);
  return true;
}

static int hook(const char* fmt, va_list args) {
  if (!xPortInIsrContext()) {
    // Room left on this task's stack right now (it grows down toward its start).
    uintptr_t sp = (uintptr_t)esp_cpu_get_sp(), base = (uintptr_t)pxTaskGetStackStart(nullptr);
    if (sp > base && sp - base > 2048 && !keepLine(fmt, args)) return 0;
  }
  return serialOut ? serialOut(fmt, args) : vprintf(fmt, args);
}

// The level applies to everything: serial, the app's view and the card. Events (setting up,
// registering, configuration changes: log_event) come through at every level.
static void applyLevel() {
  Level l = (Level)level.load();
  esp_log_level_t e = l == Level::Error ? ESP_LOG_ERROR : l == Level::Warn ? ESP_LOG_WARN : ESP_LOG_INFO;
  esp_log_level_set("*", e);
  esp_log_level_set(EVENT_TAG, ESP_LOG_INFO);
}

// ---- the card writer
static size_t fileSize(fs::FS& fs, const char* p) {
  File f = fs.open(p, "r");
  size_t n = f ? f.size() : 0;
  if (f) f.close();
  return n;
}

static void countUsed(fs::FS& fs) {
  uint32_t used = 0;
  for (int i = 1; i <= FILES; i++) used += fileSize(fs, filePath(i));
  sdUsed = used;
}

// Writes what's waiting. False if the card isn't there or wouldn't take it (the lines stay
// waiting, up to the buffer's size).
static bool flush(char* out) {
  if (!sdcard::ready()) {
    sdState = 2;
    return false;
  }
  size_t n;
  uint32_t lost;
  xSemaphoreTake(mu, portMAX_DELAY);
  n = pendLen;
  memcpy(out, pend, n);
  lost = dropped;
  xSemaphoreGive(mu);
  if (!n && !lost) return true;
  fs::FS& fs = sdcard::fs();
  fs.mkdir("/logs");
  File f = fs.open(filePath(1), FILE_APPEND);
  if (!f) {
    sdState = 3;
    return false;
  }
  bool ok = !n || f.write((const uint8_t*)out, n) == n;
  if (ok && lost) f.printf("(%u log lines were left out: the card was missing or slow)\n", (unsigned)lost);
  size_t size = f.size();
  f.close();
  if (!ok) {
    sdState = 3;
    return false;
  }
  xSemaphoreTake(mu, portMAX_DELAY);  // take out what was written; lines added since stay
  memmove(pend, pend + n, pendLen - n);
  pendLen -= n;
  dropped -= lost;
  xSemaphoreGive(mu);
  sdState = 1;
  uint32_t part = sdMB.load() * 1024u * 1024u / FILES;
  if (size >= part) {  // the newest file is full: the oldest goes, the others move along
    fs.remove(filePath(FILES));
    for (int i = FILES - 1; i >= 1; i--) fs.rename(filePath(i), filePath(i + 1));
  }
  countUsed(fs);
  return true;
}

static void writerTask(void*) {
  std::unique_ptr<char, void (*)(void*)> out((char*)heap_caps_malloc(PEND, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), heap_caps_free);
  uint32_t gen = 0;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));  // every 5 s, or sooner when half full
    if (!sdOn) {
      sdState = 0;
      continue;
    }
    if (!out) continue;
    if (sdcard::ready() && sdcard::generation() != gen) {  // a card came (back): see what's on it
      gen = sdcard::generation();
      countUsed(sdcard::fs());
    }
    flush(out.get());
  }
}

static void startWriter() {
  if (writer || !pend) return;
  if (xTaskCreatePinnedToCore(writerTask, "logsd", 6144, nullptr, 1, &writer, 0) != pdPASS) writer = nullptr;
}

void begin() {
  if (ring) return;
  mem::mustStart(mu = xSemaphoreCreateMutex(), "log (lock)");
  ring = (char*)heap_caps_calloc(LINES, LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);  // without it the app's log view is empty; the serial log goes on
  pend = (char*)heap_caps_malloc(PEND, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);         // without it there's no card copy
  serialOut = esp_log_set_vprintf(hook);  // first, so reading the settings below is filtered too
  Preferences p;
  if (p.begin("log", true)) {
    level = std::min<uint8_t>(p.getUChar("level", (uint8_t)Level::Warn), (uint8_t)Level::Info);
    if (level.load() < (uint8_t)Level::Error) level = (uint8_t)Level::Warn;
    sdOn = p.getBool("sd", false);
    sdMB = constrain((uint32_t)p.getUShort("sdMB", 16), SD_MB_MIN, SD_MB_MAX);
    p.end();
  }
  applyLevel();
  if (sdOn) startWriter();
}

bool configure(JsonVariantConst d, String& err) {
  Level l = (Level)level.load();
  if (d["level"].is<const char*>()) {
    String v = d["level"].as<const char*>();
    if (v == "error") l = Level::Error;
    else if (v == "warn") l = Level::Warn;
    else if (v == "info") l = Level::Info;
    else return err = "Pick errors, warnings or everything.", false;
  }
  uint32_t mb = sdMB;
  if (d["sdMB"].is<int>()) {
    int v = d["sdMB"];
    if (v < (int)SD_MB_MIN || v > (int)SD_MB_MAX) return err = "Keep between 1 and 1024 MB of log on the card.", false;
    mb = v;
  }
  bool on = d["sd"].is<bool>() ? d["sd"].as<bool>() : sdOn.load();
  Preferences p;
  if (!p.begin("log", false)) return err = "Couldn't save the log settings.", false;
  p.putUChar("level", (uint8_t)l);
  p.putBool("sd", on);
  p.putUShort("sdMB", (uint16_t)mb);
  p.end();
  bool changed = l != (Level)level.load() || on != sdOn.load() || mb != sdMB.load();
  level = (uint8_t)l;
  sdMB = mb;
  sdOn = on;
  applyLevel();
  if (on) startWriter();
  if (changed)
    log_event("log: detail %s, SD card copy %s (%u MB)", l == Level::Error ? "errors" : l == Level::Warn ? "warnings" : "everything",
              on ? "on" : "off", (unsigned)mb);
  return true;
}

void linesJson(JsonArray out) {
  if (!ring) return;
  // A copy taken quickly under the lock (logging waits at most 5 ms), then turned into JSON.
  std::unique_ptr<char, void (*)(void*)> copy((char*)heap_caps_malloc(LINES * LEN, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), heap_caps_free);
  if (!copy) return;
  if (xSemaphoreTake(mu, pdMS_TO_TICKS(200)) != pdTRUE) return;
  int n = count, start = (head - count + LINES) % LINES;
  memcpy(copy.get(), ring, LINES * LEN);
  xSemaphoreGive(mu);
  for (int i = 0; i < n; i++) out.add((const char*)(copy.get() + ((start + i) % LINES) * LEN));
}

void eachSavedFile(const std::function<bool(File&)>& fn) {
  if (!sdcard::ready()) return;
  if (writer) xTaskNotifyGive(writer);  // what's waiting goes to the card first (best effort)
  vTaskDelay(pdMS_TO_TICKS(300));
  for (int i = FILES; i >= 1; i--) {  // oldest first
    File f = sdcard::fs().open(filePath(i), "r");
    if (!f) continue;
    bool more = fn(f);
    f.close();
    if (!more) return;
  }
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
  o["heapLargest"] = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);  // what the Wi-Fi link can get
  o["psramFree"] = (uint32_t)ESP.getFreePsram();
  o["psramSize"] = (uint32_t)ESP.getPsramSize();
  o["rssi"] = WiFi.isConnected() ? WiFi.RSSI() : 0;
  o["ssid"] = WiFi.isConnected() ? WiFi.SSID() : String("");
  o["ip"] = netlink::ip().toString();
  o["link"] = netlink::kind();
  o["chip"] = ESP.getChipModel();
  o["time"] = (uint32_t)time(nullptr);
  Level l = (Level)level.load();
  o["logLevel"] = l == Level::Error ? "error" : l == Level::Warn ? "warn" : "info";
  o["sdLog"] = sdOn.load();
  o["sdMB"] = sdMB.load();
  static const char* states[] = {"starting", "writing", "no card", "card error"};
  o["sdState"] = sdOn ? states[sdState.load() & 3] : "off";
  o["sdUsed"] = sdUsed.load();
}

}  // namespace logbuf
