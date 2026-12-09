#include "storage.h"

#include <LittleFS.h>
#include <esp_partition.h>

#include <atomic>

#include "app_state.h"
#include "sdcard.h"
#include "mem.h"

namespace storage {
namespace {

fs::LittleFSFS radioFs;  // the "extras" partition (partitions_32mb.csv)
bool radioOk = false;
std::atomic<uint32_t> radioGen{0};

enum class Job : uint8_t { Check, Eject, Format };
SemaphoreHandle_t msgLock;
String cardMsg;  // how the last card action went (shown until the card changes again)
uint32_t msgGen = 0;
volatile bool busy = false;

void setMsg(const String& m) {
  xSemaphoreTake(msgLock, portMAX_DELAY);
  cardMsg = m;
  msgGen = sdcard::generation();
  xSemaphoreGive(msgLock);
}

void cardTaskWork(void* arg) {
  Job j = (Job)(uintptr_t)arg;
  String msg;
  if (j == Job::Check) {
    msg = sdcard::begin() ? String("Card ready") : String(sdcard::lastError());
  } else if (j == Job::Eject) {
    sdcard::end();
    msg = "You can take the card out now";
  } else if (j == Job::Format) {
    String e;
    msg = sdcard::format(e) ? String("Card erased and ready (") + sdcard::type() + ")" : e;
  }
  setMsg(msg);
  busy = false;
  touchState(false);
}
void cardTask(void* arg) {
  cardTaskWork(arg);
  vTaskDelete(nullptr);  // the work's locals are gone by now: a task that deletes itself never runs its own destructors
}

void startCardJob(Job j) {
  if (busy) return;
  busy = true;
  setMsg(j == Job::Format ? "Erasing the card…" : j == Job::Check ? "Looking for a card…" : "");
  touchState(false);
  if (xTaskCreatePinnedToCore(cardTask, "sdjob", 6144, (void*)(uintptr_t)j, 1, nullptr, 0) != pdPASS) {
    busy = false;
    setMsg("Not enough memory");
  }
}

}  // namespace

void begin() {
  msgLock = xSemaphoreCreateMutex();
  mem::mustStart(msgLock, "storage (lock)");
  // The extras partition: formatted the first time (it holds leftovers from the old layout then).
  if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "extras")) {
    radioOk = radioFs.begin(true, "/extras", 5, "extras");
    if (!radioOk) log_e("storage: the extras partition won't mount");
    else log_i("storage: radio extras %u KB free of %u KB", (unsigned)((radioFs.totalBytes() - radioFs.usedBytes()) / 1024),
               (unsigned)(radioFs.totalBytes() / 1024));
  } else {
    log_i("storage: no extras partition (16 MB layout): downloads need an SD card");
  }
  radioGen++;
  sdcard::begin();
}

void loop(uint32_t now) {
  uint32_t g = sdcard::generation();
  sdcard::loop(now);
  if (g != sdcard::generation()) touchState(false);  // the card was taken out
}

Where target() {
  if (sdcard::ready()) return Where::Card;
  if (radioOk) return Where::Radio;
  return Where::None;
}

fs::FS* fsFor(Where w) {
  if (w == Where::Card) return sdcard::ready() ? &sdcard::fs() : nullptr;
  if (w == Where::Radio) return radioOk ? &radioFs : nullptr;
  return nullptr;
}

const char* name(Where w) { return w == Where::Card ? "card" : w == Where::Radio ? "radio" : ""; }
const char* label(Where w) { return w == Where::Card ? "the SD card" : w == Where::Radio ? "the radio" : "nowhere"; }

int64_t freeBytes(Where w) {
  if (w == Where::Card) return sdcard::freeBytes();
  if (w == Where::Radio && radioOk) return (int64_t)radioFs.totalBytes() - (int64_t)radioFs.usedBytes();
  return -1;
}

void each(const std::function<void(Where, fs::FS&)>& fn) {
  for (Where w : {Where::Card, Where::Radio})
    if (fs::FS* f = fsFor(w)) fn(w, *f);
}

void spaceChanged(Where w) {
  if (w == Where::Card) sdcard::spaceChanged();
}

uint32_t changes() { return sdcard::generation() * 31u + radioGen; }

void addStatus(JsonObject o) {
  JsonObject c = o["card"].to<JsonObject>();
  c["present"] = sdcard::present();
  c["ready"] = sdcard::ready();
  if (sdcard::ready()) {
    c["type"] = sdcard::type();
    c["total"] = sdcard::totalBytes();
    c["free"] = sdcard::freeBytes();
  }
  c["busy"] = (bool)busy;
  xSemaphoreTake(msgLock, portMAX_DELAY);
  c["message"] = (busy || msgGen == sdcard::generation()) && cardMsg.length() ? cardMsg : String(sdcard::lastError());
  xSemaphoreGive(msgLock);
  if (radioOk) {
    JsonObject r = o["radio"].to<JsonObject>();
    r["total"] = (uint64_t)radioFs.totalBytes();
    r["free"] = freeBytes(Where::Radio);
  }
  o["target"] = name(target());
}

void cardCheck() { startCardJob(Job::Check); }
void cardEject() { startCardJob(Job::Eject); }
void cardFormat() { startCardJob(Job::Format); }

}  // namespace storage
