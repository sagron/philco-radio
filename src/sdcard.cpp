// The microSD slot: ESP-IDF's SD host driver talks to the card (4-bit, up to 40 MHz) and SdFat reads
// the file system, which gives exFAT as well as FAT32. The framework's SD library mounts through
// ESP-IDF's FAT driver, built without exFAT, so cards over 32 GB (sold formatted exFAT) wouldn't open.
// Wrapped as an Arduino fs::FS so the web server and the rest of the firmware use it like LittleFS.
#include "sdcard.h"
#include "logbuf.h"

#include <FSImpl.h>
#include <SdFat.h>
#include <driver/sdmmc_host.h>
#include <esp_log.h>
#include <sd_pwr_ctrl_by_on_chip_ldo.h>
#include <sdmmc_cmd.h>
#include <time.h>

#include <atomic>
#include <memory>

#include "config.h"
#include "esp32-hal-ldo.h"

namespace sdcard {
namespace {

SemaphoreHandle_t mtx;  // every SdFat call and card change goes through this (it's recursive)
struct Lock {
  Lock() { xSemaphoreTakeRecursive(mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGiveRecursive(mtx); }
};

sdmmc_card_t* card = nullptr;
sd_pwr_ctrl_handle_t pwr = nullptr;
bool slotUp = false;
FsVolume vol;
bool volOk = false;
std::atomic<uint32_t> gen{1};
volatile int64_t freeCache = -1;
volatile bool counting = false;
const char* err = "";
uint32_t ioErrors = 0;

// SdFat's view of the card: whole 512-byte sectors.
class CardDevice : public FsBlockDeviceInterface {
 public:
  bool isBusy() override { return false; }
  bool readSector(Sector_t s, uint8_t* dst) override { return readSectors(s, dst, 1); }
  bool readSectors(Sector_t s, uint8_t* dst, size_t n) override {
    return card && ok(sdmmc_read_sectors(card, dst, s, n));
  }
  Sector_t sectorCount() override { return card ? (Sector_t)card->csd.capacity : 0; }
  bool syncDevice() override { return true; }
  bool writeSector(Sector_t s, const uint8_t* src) override { return writeSectors(s, src, 1); }
  bool writeSectors(Sector_t s, const uint8_t* src, size_t n) override {
    return card && ok(sdmmc_write_sectors(card, src, s, n));
  }

 private:
  static bool ok(esp_err_t e) {
    if (e != ESP_OK) ioErrors++;
    return e == ESP_OK;
  }
};
CardDevice dev;

// The card-probing messages ESP-IDF prints when a slot is empty, hushed while we look.
const char* const LOG_TAGS[] = {"sdmmc_common", "sdmmc_init", "sdmmc_cmd", "sdmmc_sd", "sdmmc_req", "sdmmc_periph"};
struct Quiet {
  esp_log_level_t was[sizeof(LOG_TAGS) / sizeof(LOG_TAGS[0])];
  Quiet() {
    for (size_t i = 0; i < sizeof(LOG_TAGS) / sizeof(LOG_TAGS[0]); i++) {
      was[i] = esp_log_level_get(LOG_TAGS[i]);
      esp_log_level_set(LOG_TAGS[i], ESP_LOG_NONE);
    }
  }
  ~Quiet() {
    for (size_t i = 0; i < sizeof(LOG_TAGS) / sizeof(LOG_TAGS[0]); i++) esp_log_level_set(LOG_TAGS[i], was[i]);
  }
};

void powerOff() {
  if (slotUp) sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_0);
  slotUp = false;
  free(card);
  card = nullptr;
  if (pwr) {
    sd_pwr_ctrl_del_on_chip_ldo(pwr);
    pwr = nullptr;
    ldoSdmmcDriverDetached(SD_IO_LDO_CHANNEL);
  }
  pinMode(PIN_SD_POWER, OUTPUT);
  digitalWrite(PIN_SD_POWER, HIGH);  // card off
}

bool cardUp(int freqKhz, int width) {
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.slot = SDMMC_HOST_SLOT_0;
  host.flags = (width == 4 ? SDMMC_HOST_FLAG_4BIT : SDMMC_HOST_FLAG_1BIT) | SDMMC_HOST_FLAG_DEINIT_ARG;
  host.max_freq_khz = freqKhz;
  host.pwr_ctrl_handle = pwr;
  // Slot 0 has fixed pins (GPIO 39-44 through the IO MUX); 0 means "not set" to the driver.
  sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
  slot.clk = slot.cmd = slot.d0 = slot.d1 = slot.d2 = slot.d3 = GPIO_NUM_0;
  slot.d4 = slot.d5 = slot.d6 = slot.d7 = GPIO_NUM_0;
  slot.cd = SDMMC_SLOT_NO_CD;
  slot.wp = SDMMC_SLOT_NO_WP;
  slot.width = width;
  slot.flags = 0;
  esp_err_t e = sdmmc_host_init();
  if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
  if (sdmmc_host_init_slot(SDMMC_HOST_SLOT_0, &slot) != ESP_OK) return false;
  slotUp = true;
  card = (sdmmc_card_t*)calloc(1, sizeof(sdmmc_card_t));
  if (card && sdmmc_card_init(&host, card) == ESP_OK) return true;
  free(card);
  card = nullptr;
  sdmmc_host_deinit_slot(SDMMC_HOST_SLOT_0);
  slotUp = false;
  return false;
}

void countFree(void*) {
  int64_t n = -1;
  uint32_t g;
  {
    Lock l;
    g = gen;
    if (volOk) {
      int32_t c = vol.freeClusterCount();
      if (c >= 0) n = (int64_t)c * vol.bytesPerCluster();
    }
  }
  if (g == gen) freeCache = n;
  counting = false;
  vTaskDelete(nullptr);
}

void startCount() {
  freeCache = -1;
  if (counting || !volOk) return;
  counting = true;
  if (xTaskCreate(countFree, "sdfree", 4096, nullptr, 1, nullptr) != pdPASS) counting = false;
}

bool openVolume() {
  volOk = vol.begin(&dev, false, 1) || vol.begin(&dev, false, 0);  // partition 1, or no partition table
  gen++;
  err = volOk ? "" : "The card has no FAT32 or exFAT file system (format it in Settings, or on a computer)";
  if (volOk) startCount();
  return volOk;
}

// ---------------------------------------------------------------- fs::FS wrapper
String joinPath(const String& dir, const char* name) {
  return dir.endsWith("/") ? dir + name : dir + "/" + name;
}

class SdFile : public fs::FileImpl {
 public:
  explicit SdFile(const String& path) : path_(path), gen_(gen) { new (mem_) FsFile(); }
  ~SdFile() override { close(); }
  FsFile& f() { return *reinterpret_cast<FsFile*>(mem_); }
  const FsFile& f() const { return *reinterpret_cast<const FsFile*>(mem_); }
  void setPath(const String& p) { path_ = p; }
  bool live() const { return !closed_ && gen_ == gen && volOk; }

  size_t write(const uint8_t* buf, size_t size) override {
    Lock l;
    if (!live()) return 0;
    size_t n = f().write(buf, size);
    return n <= size ? n : 0;
  }
  size_t read(uint8_t* buf, size_t size) override {
    Lock l;
    if (!live()) return 0;
    int n = f().read(buf, size);
    return n > 0 ? (size_t)n : 0;
  }
  void flush() override {
    Lock l;
    if (live()) f().sync();
  }
  bool seek(uint32_t pos, SeekMode mode) override {
    Lock l;
    if (!live()) return false;
    uint64_t to = mode == SeekSet ? pos : mode == SeekCur ? f().curPosition() + pos : f().fileSize() + (int32_t)pos;
    return f().seekSet(to);
  }
  size_t position() const override {
    Lock l;
    return live() ? (size_t)std::min<uint64_t>(f().curPosition(), SIZE_MAX) : 0;
  }
  size_t size() const override {
    Lock l;
    return live() ? (size_t)std::min<uint64_t>(f().fileSize(), SIZE_MAX) : 0;
  }
  bool setBufferSize(size_t) override { return true; }
  void close() override {
    Lock l;
    // A file from before the card went away is just dropped: closing it would write to whatever card
    // is in the slot now. (SdFat files hold no memory of their own; nothing leaks.)
    if (live() && f().isOpen()) f().close();
    closed_ = true;
  }
  time_t getLastWrite() override {
    Lock l;
    uint16_t d, t;
    if (!live() || !f().getModifyDateTime(&d, &t)) return 0;
    struct tm tm = {};
    tm.tm_year = (d >> 9) + 80;
    tm.tm_mon = ((d >> 5) & 15) - 1;
    tm.tm_mday = d & 31;
    tm.tm_hour = t >> 11;
    tm.tm_min = (t >> 5) & 63;
    tm.tm_sec = (t & 31) * 2;
    return mktime(&tm);
  }
  const char* path() const override { return path_.c_str(); }
  const char* name() const override {
    int s = path_.lastIndexOf('/');
    return path_.c_str() + (s < 0 ? 0 : s + 1);
  }
  boolean isDirectory() override {
    Lock l;
    return live() && f().isDir();
  }
  fs::FileImplPtr openNextFile(const char*) override {
    Lock l;
    if (!live() || !f().isDir()) return nullptr;
    auto n = std::make_shared<SdFile>(path_);
    if (!n->f().openNext(&f(), O_RDONLY)) return nullptr;
    char nm[256];
    n->f().getName(nm, sizeof nm);
    n->setPath(joinPath(path_, nm));
    return n;
  }
  boolean seekDir(long) override { return false; }
  String getNextFileName() override { return getNextFileName(nullptr); }
  String getNextFileName(bool* isDir) override {
    Lock l;
    auto n = openNextFile("r");
    if (!n) return "";
    if (isDir) *isDir = n->isDirectory();
    String p = n->path();
    n->close();
    return p;
  }
  void rewindDirectory() override {
    Lock l;
    if (live()) f().rewind();
  }
  operator bool() override { return live() && f().isOpen(); }

 private:
  alignas(FsFile) uint8_t mem_[sizeof(FsFile)];  // never destroyed: see close()
  String path_;
  uint32_t gen_;
  bool closed_ = false;
};

class SdFs : public fs::FSImpl {
 public:
  fs::FileImplPtr open(const char* path, const char* mode, const bool create) override {
    Lock l;
    if (!volOk || !path || *path != '/') return nullptr;
    bool plus = strchr(mode, '+');
    oflag_t fl = O_RDONLY;
    if (*mode == 'r') fl = plus ? O_RDWR : O_RDONLY;
    else if (*mode == 'w') fl = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
    else if (*mode == 'a') fl = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
    if (create && *mode != 'r') {  // make the folders on the way
      String p = path;
      int s = p.lastIndexOf('/');
      if (s > 0) vol.mkdir(p.substring(0, s).c_str(), true);
    }
    auto f = std::make_shared<SdFile>(path);
    if (!f->f().open(&vol, path, fl)) return nullptr;
    return f;
  }
  bool exists(const char* path) override {
    Lock l;
    if (!volOk) return false;
    return !strcmp(path, "/") || vol.exists(path);
  }
  bool rename(const char* from, const char* to) override {
    Lock l;
    return volOk && vol.rename(from, to);
  }
  bool remove(const char* path) override {
    Lock l;
    return volOk && vol.remove(path);
  }
  bool mkdir(const char* path) override {
    Lock l;
    return volOk && vol.mkdir(path, true);
  }
  bool rmdir(const char* path) override {
    Lock l;
    return volOk && vol.rmdir(path);
  }
};

fs::FS sdfs(std::make_shared<SdFs>());

}  // namespace

bool begin() {
  if (!mtx) mtx = xSemaphoreCreateRecursiveMutex();
  Lock l;
  if (volOk) return true;
  if (card) return openVolume();  // the card is up; try its file system again (e.g. after a format)
  // Its I/O voltage first (LDO channel 4, which also feeds GPIO 39-48), then the card's own power.
  sd_pwr_ctrl_ldo_config_t ldo = {};
  ldo.ldo_chan_id = SD_IO_LDO_CHANNEL;
  ldoSdmmcPrepareAcquire(SD_IO_LDO_CHANNEL);
  if (sd_pwr_ctrl_new_on_chip_ldo(&ldo, &pwr) != ESP_OK) {
    ldoSdmmcDriverCreateFailed(SD_IO_LDO_CHANNEL);
    pwr = nullptr;
    err = "The card slot's power supply didn't start";
    log_e("sdcard: couldn't take LDO channel %d", SD_IO_LDO_CHANNEL);
    return false;
  }
  ldoSdmmcDriverAttached(SD_IO_LDO_CHANNEL);
  pinMode(PIN_SD_POWER, OUTPUT);
  digitalWrite(PIN_SD_POWER, HIGH);  // off for a moment, so the card starts clean
  delay(50);
  digitalWrite(PIN_SD_POWER, LOW);
  delay(20);
  bool up;
  {
    Quiet q;
    up = cardUp(SDMMC_FREQ_HIGHSPEED, 4) || cardUp(SDMMC_FREQ_DEFAULT, 4) || cardUp(SDMMC_FREQ_DEFAULT, 1);
  }
  if (!up) {
    powerOff();
    err = "No card in the slot";
    log_i("sdcard: no card");
    return false;
  }
  ioErrors = 0;
  bool ok = openVolume();
  log_event("sdcard: %llu MB card, %s", (unsigned long long)card->csd.capacity * card->csd.sector_size / 1000000,
        ok ? type() : "no file system");
  return ok;
}

void end() {
  if (!mtx) return;
  Lock l;
  volOk = false;
  gen++;
  freeCache = -1;
  powerOff();
  err = "";
}

void loop(uint32_t now) {
  static uint32_t last = 0;
  if (!card || now - last < 5000) return;
  last = now;
  if (xSemaphoreTakeRecursive(mtx, 0) != pdTRUE) return;  // busy: look next time
  static uint8_t misses = 0;
  bool there = sdmmc_get_status(card) == ESP_OK;
  misses = there ? 0 : misses + 1;
  if (misses >= 2) {
    log_w("sdcard: the card was taken out");
    volOk = false;
    gen++;
    freeCache = -1;
    powerOff();
    err = "The card was taken out";
    misses = 0;
  }
  xSemaphoreGiveRecursive(mtx);
}

bool present() { return card != nullptr; }
bool ready() { return volOk; }
fs::FS& fs() { return sdfs; }
const char* lastError() { return err; }
uint32_t generation() { return gen; }

const char* type() {
  if (!volOk) return "";
  switch (vol.fatType()) {
    case FAT_TYPE_EXFAT: return "exFAT";
    case 32: return "FAT32";
    case 16: return "FAT16";
    default: return "FAT";
  }
}

uint64_t totalBytes() {
  if (!volOk) return 0;
  Lock l;
  return volOk ? (uint64_t)vol.clusterCount() * vol.bytesPerCluster() : 0;
}

int64_t freeBytes() { return volOk ? (int64_t)freeCache : -1; }

void spaceChanged() {
  if (!mtx) return;
  Lock l;
  startCount();
}

bool format(String& e) {
  if (!mtx) mtx = xSemaphoreCreateRecursiveMutex();
  Lock l;
  if (!card) begin();  // a card with no file system stays powered, ready for this
  if (!card) return e = lastError(), false;
  volOk = false;
  gen++;
  freeCache = -1;
  uint8_t* buf = (uint8_t*)heap_caps_aligned_alloc(64, 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  if (!buf) return e = "Not enough memory", false;
  FsFormatter fmt;
  bool ok = fmt.format(&dev, buf);
  heap_caps_free(buf);
  if (!ok) {
    log_e("sdcard: format failed");
    return e = "Formatting the card failed", false;
  }
  if (!openVolume()) return e = "The card was formatted but won't open", false;
  log_event("sdcard: formatted %s", type());
  return true;
}

}  // namespace sdcard
