#include "mem.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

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

uint32_t failures() { return failed; }

}  // namespace mem
