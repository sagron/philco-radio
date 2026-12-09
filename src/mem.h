#pragma once

// Memory: how the radio's code asks for it, and what happens when there isn't enough.
//
//   - Nothing sized for data goes on a task's stack: stacks are small and fixed (platformio.ini
//     fails the build on any function that takes more than 3 KB of one). Buffers for a stream, a
//     request, a file or a key are a Scratch, on the heap, for as long as they're needed.
//   - Memory sized by something from outside (a file, a download, a request, a backup) is asked
//     for so that running out is an answer, not a crash: a Scratch, new (std::nothrow), malloc with
//     a check, or a container inside try/catch (std::bad_alloc). The caller then fails cleanly and
//     says so, and nothing half-made is saved: settings::saveJson won't save a JSON document that
//     ran out of room, and every settings file is written whole or not at all.
//   - What a module needs to run at all (its task, queue, lock) is made once, at start or (a lock)
//     the first time it's needed (mustLock); if even that fails, mustStart() logs which and
//     restarts the radio (rollback.cpp takes a version that
//     keeps failing to start back to the previous one).
//   - Small, fixed allocations everywhere else (a short String, a few list entries) aren't checked
//     one by one: if those fail the radio can't do anything useful, and a failed new aborts and
//     restarts it. Every failed allocation is logged as it happens (watchFailures).

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <mbedtls/platform_util.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>

// A working buffer on the heap. Check ok(): it's empty if the memory ran out. It's wiped before
// it's freed, since some hold private keys.
class Scratch {
 public:
  explicit Scratch(size_t n) : p_(new (std::nothrow) uint8_t[n ? n : 1]), n_(p_ ? n : 0) {}
  ~Scratch() {
    if (!p_) return;
    mbedtls_platform_zeroize(p_, n_);
    delete[] p_;
  }
  Scratch(const Scratch&) = delete;
  Scratch& operator=(const Scratch&) = delete;

  bool ok() const { return p_ != nullptr; }
  uint8_t* data() { return p_; }
  char* chars() { return reinterpret_cast<char*>(p_); }
  size_t size() const { return n_; }

 private:
  uint8_t* p_;
  size_t n_;
};

namespace mem {

// At start: something a module can't run without wasn't made. Logs it and restarts the radio.
void mustStart(bool made, const char* what);
// A module's lock, made the first time any task needs it, so it's there however early the module
// is used: nothing has to wait for a begin() or load(). Keep it in a function's static (C++ makes
// that once, even with two tasks at it):
//   static SemaphoreHandle_t lock() { static SemaphoreHandle_t m = mem::mustLock("moods (lock)", true); return m; }
// If even that fails, it's mustStart's restart.
SemaphoreHandle_t mustLock(const char* what, bool recursive = false);
// Logs every allocation that fails, anywhere, with its size and the task that asked (from start).
void watchFailures();
void tlsInPsram();  // encrypted connections' memory in PSRAM (call before the first one)
// Ordinary allocations of 1 KB and up go to PSRAM (the framework's cutoff is 4 KB). That takes the
// network's packet buffers (about 1.5 KB each, up to 64 KB queued per connection) out of the chip's
// own RAM, which the Wi-Fi link needs for every packet it moves. Call first thing at start.
void bigAllocsInPsram();
// Failed allocations since start, for the radio's status.
uint32_t failures();

// Work that comes now and then (a certificate renewal, a download, a settings copy) runs in its
// own task, made when there's work and gone when it's done, so its stack isn't held in the chip's
// own RAM all day. kick() from anywhere but an interrupt: the work runs soon, and a kick while it's
// running gets one more run after. If the task can't be made, the next kick tries again.
//   static mem::OnDemand job("acme", 16384, renewal);   ...   job.kick();
class OnDemand {
 public:
  OnDemand(const char* name, uint32_t stack, void (*work)(), UBaseType_t priority = 1)
      : name_(name), stack_(stack), work_(work), priority_(priority) {}
  void kick();
  bool busy() const { return running_; }

 private:
  static void run(void* self);
  const char* name_;
  uint32_t stack_;
  void (*work_)();
  UBaseType_t priority_;
  std::atomic<bool> running_{false}, again_{false};
};

// A stack running low (under 1.5 kB left at its deepest so far) is logged, once per task, so a stack
// sized too small shows up before it overflows. Call now and then from the main loop.
void checkStacks(uint32_t now);

}  // namespace mem
