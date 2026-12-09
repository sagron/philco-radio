#include "mem.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <mbedtls/platform.h>

#include <atomic>

namespace mem {

namespace {

std::atomic<uint32_t> failed{0};

// Runs inside the allocator: it mustn't allocate, so the ROM's own printf, not the log.
void onFailed(size_t size, uint32_t caps, const char* fn) {
  failed++;
  TaskHandle_t t = xTaskGetCurrentTaskHandle();
  esp_rom_printf("mem: %s couldn't get %u bytes (caps 0x%x) for %s; largest free block %u\n", fn, (unsigned)size,
                 (unsigned)caps, t ? pcTaskGetName(t) : "start-up",
                 (unsigned)heap_caps_get_largest_free_block(caps & ~MALLOC_CAP_EXEC));
}

}  // namespace

void mustStart(bool made, const char* what) {
  if (made) return;
  log_e("mem: out of memory starting %s: restarting", what);
  delay(200);  // let the line out
  abort();
}

SemaphoreHandle_t mustLock(const char* what, bool recursive) {
  SemaphoreHandle_t m = recursive ? xSemaphoreCreateRecursiveMutex() : xSemaphoreCreateMutex();
  mustStart(m != nullptr, what);
  return m;
}

void watchFailures() { heap_caps_register_failed_alloc_callback(onFailed); }

// The framework is built to keep every encrypted connection's memory (about 40 kB each: two 16 kB
// record buffers plus the handshake) in the chip's own RAM. That RAM is small, and the Wi-Fi link
// needs it too: when the radio comes online and several connections start at once, the link's
// buffers ran out and its driver restarted the radio. The radio has 32 MB of PSRAM, so
// connections live there; the chip's RAM is used only if the PSRAM is somehow full.
static void* tlsCalloc(size_t n, size_t size) {
  void* p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
static void tlsFree(void* p) { heap_caps_free(p); }
void tlsInPsram() { mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree); }
// Anything that must be in the chip's own RAM (DMA buffers, task stacks) asks for it by its caps,
// so this only moves plain malloc/new. They still fall back to internal RAM if PSRAM is full.
void bigAllocsInPsram() { heap_caps_malloc_extmem_enable(1024); }

uint32_t failures() { return failed; }

void OnDemand::kick() {
  again_ = true;
  if (running_.exchange(true)) return;  // running: it sees again_ and goes round once more
  if (xTaskCreatePinnedToCore(run, name_, stack_, this, priority_, nullptr, 0) != pdPASS) {
    running_ = false;  // again_ stays set: the next kick tries to make the task again
    log_e("mem: no room to start %s (%u bytes of stack); it'll try again next time", name_, (unsigned)stack_);
  }
}

void OnDemand::run(void* self) {
  auto* o = static_cast<OnDemand*>(self);
  for (;;) {
    while (o->again_.exchange(false)) o->work_();
    o->running_ = false;
    // A kick between the last check and here found it still running and left the work to us.
    if (!o->again_ || o->running_.exchange(true)) break;
  }
  vTaskDelete(nullptr);
}

void checkStacks(uint32_t now) {
  static uint32_t last = 0;
  if (now - last < 60000) return;
  last = now;
  static char warned[24][16];  // tasks already logged (names are at most 16 characters)
  static int nWarned = 0;
  UBaseType_t n = uxTaskGetNumberOfTasks() + 4;
  auto* ts = static_cast<TaskStatus_t*>(heap_caps_malloc(n * sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM));
  if (!ts) return;
  n = uxTaskGetSystemState(ts, n, nullptr);
  for (UBaseType_t i = 0; i < n; i++) {
    if (ts[i].usStackHighWaterMark >= 1536 || !strncmp(ts[i].pcTaskName, "IDLE", 4)) continue;
    bool seen = false;
    for (int k = 0; k < nWarned && !seen; k++) seen = !strncmp(warned[k], ts[i].pcTaskName, 15);
    if (seen) continue;
    if (nWarned < 24) strlcpy(warned[nWarned++], ts[i].pcTaskName, 16);
    log_w("mem: task %s has only %u bytes of stack to spare", ts[i].pcTaskName, (unsigned)ts[i].usStackHighWaterMark);
  }
  heap_caps_free(ts);
}

}  // namespace mem
