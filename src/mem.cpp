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

}  // namespace mem
