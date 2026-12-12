#include "fw_update.h"
#include "logbuf.h"

#include <HTTPClient.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <Update.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <vector>

#include "acme_logic.h"
#include "app_state.h"
#include "checksum.h"
#include "ca_bundle.h"
#include "config.h"
#include "dial.h"
#include "extras.h"
#include "release_key.h"
#include "rollback.h"
#include "settings.h"
#include "netlink.h"
#include "mem.h"

namespace fwupdate {

enum class Phase : uint8_t { Idle, Checking, Installing };
static std::atomic<Phase> phase{Phase::Idle};
static String latest, notes, fwUrl, fsUrl, fwSigUrl, fsSigUrl, message;
// Published SHA-256 of each file: GitHub's own asset digest when it gives one, and the release's
// .sha256 file. Every download is checked against them before anything is written to flash.
static String fwDigest, fsDigest, fwShaUrl, fsShaUrl;
static bool available = false;
static uint32_t lastCheck = 0;   // millis
static bool everChecked = false;
static std::atomic<int> progress{0};  // 0..100 while installing
static std::atomic<bool> done{false};
static bool requestedCheck = false, requestedInstall = false;
// Automatic updates: install a new release by itself at night while the radio is off.
static bool autoInstall = true;
static bool automatic = false;  // the build offered may install by itself (a newer one of the channel running)
// Development builds follow the development channel unless it's been set otherwise.
static shantyman::UpdateChannel channel =
    strncmp(FW_VERSION, "dev", 3) == 0 ? shantyman::UpdateChannel::Dev : shantyman::UpdateChannel::Stable;
static String failedTag;  // a release that failed to install isn't retried automatically
static String installErr;  // why the last install failed, for the admin's alerts
static const char* FW_ASSET = "firmware.bin";
static const char* FS_ASSET = "littlefs.bin";
static SemaphoreHandle_t lock;
struct Guard {
  Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(lock); }
};

const uint8_t* caBundle() { return CA_BUNDLE; }
size_t caBundleLen() { return CA_BUNDLE_LEN; }

static void secure(WiFiClientSecure& c) {
  c.setCACertBundle(CA_BUNDLE, CA_BUNDLE_LEN);  // verified: no update from anywhere else
  c.setTimeout(15);
}

// The release's files and their checksums, read from one release in GitHub's list.
struct Release {
  String tag, body, fw, fs, fwSig, fsSig, fwDig, fsDig, fwSha, fsSha;
};
static Release readRelease(JsonObjectConst r) {
  Release x;
  x.tag = (const char*)(r["tag_name"] | "");
  x.body = (const char*)(r["body"] | "");
  if (x.body.length() > 400) x.body = x.body.substring(0, 400) + "…";
  for (JsonObjectConst a : r["assets"].as<JsonArrayConst>()) {
    String n = a["name"] | "";
    String url = (const char*)(a["browser_download_url"] | ""), dig = (const char*)(a["digest"] | "");
    if (n == FW_ASSET) x.fw = url, x.fwDig = dig;
    if (n == FS_ASSET) x.fs = url, x.fsDig = dig;
    if (n == String(FW_ASSET) + ".sha256") x.fwSha = url;
    if (n == String(FS_ASSET) + ".sha256") x.fsSha = url;
    if (n == String(FW_ASSET) + ".sig") x.fwSig = url;
    if (n == String(FS_ASSET) + ".sig") x.fsSig = url;
  }
  return x;
}

static void checkTaskWork() {
  WiFiClientSecure tls;
  secure(tls);
  HTTPClient http;
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  http.setTimeout(15000);
  bool dev = channel == shantyman::UpdateChannel::Dev;
  // Stable: GitHub's latest release (it never names a pre-release). Development: the newest of the
  // recent pre-releases, the build of every change to main ("dev.57").
  String api = String(FW_RELEASES_API) + (dev ? "?per_page=8" : "/latest");
  String msg;
  Release best;
  if (http.begin(tls, api)) {
    http.addHeader("Accept", "application/vnd.github+json");
    int code = http.GET();
    if (code == 200) {
      JsonDocument filter;
      JsonObject f = dev ? filter[0].to<JsonObject>() : filter.to<JsonObject>();
      f["tag_name"] = true;
      f["body"] = true;
      f["assets"][0]["name"] = true;
      f["assets"][0]["browser_download_url"] = true;
      f["assets"][0]["digest"] = true;
      JsonDocument doc;
      if (!deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter))) {
        if (!dev) {
          best = readRelease(doc.as<JsonObjectConst>());
        } else {
          for (JsonObjectConst r : doc.as<JsonArrayConst>()) {
            const char* t = r["tag_name"] | "";
            if (shantyman::devBuild(t) > shantyman::devBuild(best.tag.c_str())) best = readRelease(r);
          }
        }
        if (best.tag.isEmpty()) msg = dev ? "No development builds published yet" : "No releases published yet";
        else if (best.fw.isEmpty()) msg = "The newest build has no firmware file";
      } else {
        msg = "Couldn't read the release info";
      }
    } else if (code == 404) {
      msg = "No releases published yet";
    } else {
      msg = code < 0 ? "Couldn't reach GitHub (" + HTTPClient::errorToString(code) + ")" : "GitHub said " + String(code);
    }
    http.end();
  } else {
    msg = "Couldn't reach GitHub";
  }
  String tag = best.tag, body = best.body, fw = best.fw, fs = best.fs, fwSig = best.fwSig, fsSig = best.fsSig,
         fwDig = best.fwDig, fsDig = best.fsDig, fwSha = best.fwSha, fsSha = best.fsSha;
  {
    Guard g;
    if (msg.isEmpty()) {
      latest = tag;
      notes = body;
      fwUrl = fw;
      fsUrl = fs;
      fwSigUrl = fwSig;
      fsSigUrl = fsSig;
      fwDigest = fwDig;
      fsDigest = fsDig;
      fwShaUrl = fwSha;
      fsShaUrl = fsSha;
      shantyman::UpdateOffer o = shantyman::updateOffer(tag.c_str(), FW_VERSION, channel);
      available = o.offered;
      automatic = o.automatic;
      message = !available ? "Up to date" : o.automatic ? "Version " + tag + " is available" : "Version " + tag + " is available on this channel: tap Update to move to it";
    } else {
      message = msg;
    }
  }
  done = true;
}
static void checkTask(void*) {
  checkTaskWork();
  vTaskDelete(nullptr);  // the work's locals are gone by now: a task that deletes itself never runs its own destructors
}

// Files on the filesystem that belong to you, not to the app: kept across updates of the web
// files (a new filesystem image would wipe them). Which ones: every Backup and Carry file in
// settings_registry.h, so a new kind of file can't be forgotten here (tools/check_settings.py).
Kept keepUserData() {
  settings::holdCopy();  // the radio's own copy reads these files too: it waits until they're back
  Kept k;
  try {
    settings::eachKeptFile([&](const String& path) {
      if (!k.ok) return;
      File f = LittleFS.open(path, "r");
      if (!f || f.isDirectory()) return;
      std::vector<uint8_t> bytes(f.size());
      if (f.read(bytes.data(), bytes.size()) != bytes.size()) {
        log_e("fwupdate: %s couldn't be read to keep it", path.c_str());
        k.ok = false;
        return;
      }
      k.files.emplace_back(path, std::move(bytes));
    });
  } catch (const std::bad_alloc&) {
    log_e("fwupdate: not enough memory to hold your files while the web files are replaced");
    k.ok = false;
  }
  if (!k.ok) {
    k.files.clear();
    settings::releaseCopy();
  }
  return k;
}

bool restoreUserData(const Kept& k) {
  bool ok = true;
  for (auto& f : k.files) {
    if (settings::putFile(f.first, f.second.data(), f.second.size())) continue;
    // The radio's own copy may be up to 10 minutes old, but it beats the file missing.
    bool fromCopy = settings::fromCopy(f.first);
    log_e("fwupdate: %s couldn't be put back%s", f.first.c_str(), fromCopy ? "; the radio's own copy went in instead" : "");
    ok &= fromCopy;
  }
  settings::releaseCopy();
  return ok;
}

// Release files are fetched whole into memory (PSRAM), checked, and only then written, so a
// half-downloaded or wrongly signed file never touches the flash.
struct Blob {
  uint8_t* data = nullptr;
  size_t len = 0;
  ~Blob() { free(data); }
};

// A dropped connection (the Wi-Fi blinks, or the file host closes it) picks up where it stopped
// with a Range request instead of starting over, up to 4 tries. What has already arrived in the
// connection's buffer is read even after the other end has closed it.
static bool fetch(const String& url, Blob& b, size_t maxLen, int p0, int span, String& err) {
  size_t size = 0, got = 0;
  for (int attempt = 0; attempt < 4; attempt++) {
    WiFiClientSecure tls;
    secure(tls);
    HTTPClient http;
    http.setUserAgent("ShantymanRadio/" FW_VERSION);
    http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);  // GitHub redirects to its file host
    http.setTimeout(20000);
    if (!http.begin(tls, url)) {
      err = "Couldn't reach GitHub";
      continue;
    }
    if (got) http.addHeader("Range", "bytes=" + String((unsigned)got) + "-");
    int code = http.GET();
    if (!got) {  // the first try: the whole file
      int n = http.getSize();
      if (code != 200 || n <= 0 || (size_t)n > maxLen) {
        http.end();
        err = code != 200 ? "Download failed (" + String(code) + ")" : String("The file is the wrong size");
        if (code > 0 && code != 200) return false;  // GitHub answered: trying again won't change it
        continue;
      }
      size = n;
      if (!b.data) b.data = (uint8_t*)ps_malloc(size);
      if (!b.data) {
        http.end();
        return err = "Not enough memory for the download", false;
      }
    } else if (code == 200) {
      got = 0;  // the host sent the whole file again instead of the rest: take it from the start
    } else if (code != 206) {
      http.end();
      err = "Download failed (" + String(code) + ")";
      continue;
    }
    WiFiClient* in = http.getStreamPtr();
    uint32_t idle = millis();
    while (got < size && (http.connected() || in->available())) {
      size_t n = in->available();
      if (!n) {
        if (millis() - idle > 20000) break;
        delay(2);
        continue;
      }
      got += in->readBytes(b.data + got, std::min(n, size - got));
      idle = millis();
      if (span) progress = p0 + (int)((uint64_t)got * span / size);
    }
    http.end();
    if (got == size) {
      b.len = got;
      return true;
    }
    log_w("fwupdate: the download stopped at %u of %u bytes; picking up from there", (unsigned)got, (unsigned)size);
    err = "The download stopped part way";
  }
  b.len = got;
  return false;
}

// Checks the release's signature when this firmware has a release key; true when it has none.
static bool signatureOk(const Blob& img, const String& sigUrl, const char* what, String& err) {
  if (!RELEASE_PUBKEY_PEM[0]) return true;
  if (sigUrl.isEmpty()) return err = String("The release's ") + what + " isn't signed", false;
  Blob sig;
  if (!fetch(sigUrl, sig, 512, 0, 0, err)) return false;
  uint8_t hash[32];
  shantyman::sha256(img.data, img.len, hash);
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  bool ok = !mbedtls_pk_parse_public_key(&pk, (const unsigned char*)RELEASE_PUBKEY_PEM, sizeof RELEASE_PUBKEY_PEM) &&
            !mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, 32, sig.data, sig.len);
  mbedtls_pk_free(&pk);
  if (!ok) err = String("The release's ") + what + " has a bad signature — not installed";
  return ok;
}

// The download must match the release's published SHA-256 — GitHub's digest and/or the .sha256
// file (both, when there are both) — so a cut-off or garbled download is never installed. This
// holds whether or not the release is signed.
static bool checksumOk(const Blob& img, const String& digest, const String& shaUrl, const char* what,
                       uint8_t hash[32], String& err) {
  shantyman::sha256(img.data, img.len, hash);
  int sources = 0;
  uint8_t want[32];
  if (digest.startsWith("sha256:")) {
    if (!shantyman::parseSha256(digest.c_str(), want)) return err = String("The ") + what + " checksum is unreadable", false;
    if (memcmp(want, hash, 32)) return err = String("The ") + what + " download is corrupt (checksum mismatch)", false;
    sources++;
  }
  if (!shaUrl.isEmpty()) {
    Blob sum;
    if (!fetch(shaUrl, sum, 512, 0, 0, err)) return false;
    if (!shantyman::parseSha256(std::string((const char*)sum.data, sum.len), want))
      return err = String("The ") + what + " checksum file is unreadable", false;
    if (memcmp(want, hash, 32)) return err = String("The ") + what + " download is corrupt (checksum mismatch)", false;
    sources++;
  }
  if (!sources) return err = String("The release has no checksum for the ") + what + " — not installed", false;
  log_i("%s SHA-256 %s verified (%d source%s)", what, shantyman::hex32(hash).c_str(), sources, sources > 1 ? "s" : "");
  return true;
}

// Reads back what was just written and checks it against the download's hash, so a bad flash
// write is caught rather than found at the next start.
static bool flashMatches(const esp_partition_t* part, size_t len, const uint8_t want[32]) {
  if (!part || len > part->size) return false;
  Scratch buf(4096);
  if (!buf.ok()) return false;  // can't check it: treated as not written
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  bool ok = true;
  for (size_t off = 0; off < len && ok; off += buf.size()) {
    size_t n = std::min(buf.size(), len - off);
    ok = esp_partition_read(part, off, buf.data(), n) == ESP_OK;
    if (ok) mbedtls_sha256_update(&c, buf.data(), n);
  }
  uint8_t got[32];
  mbedtls_sha256_finish(&c, got);
  mbedtls_sha256_free(&c);
  return ok && !memcmp(got, want, 32);
}

// The web files' partition, "spiffs" (LittleFS inside; never "extras", the downloads space).
static const esp_partition_t* fsPartition() {
  const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
  if (!p) p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
  if (!p) p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x83 /* LittleFS */, nullptr);
  return p;
}

static bool writeOnce(const Blob& img, int kind, int p0, int span, String& err) {
  if (!Update.begin(img.len, kind, -1, LOW, kind == U_SPIFFS ? "spiffs" : nullptr)) return err = Update.errorString(), false;
  for (size_t off = 0; off < img.len; off += 4096) {
    size_t n = std::min((size_t)4096, img.len - off);
    if (Update.write(img.data + off, n) != n) {
      Update.abort();
      return err = Update.errorString(), false;
    }
    progress = p0 + (int)((uint64_t)(off + n) * span / img.len);
  }
  if (!Update.end(true)) return err = Update.errorString(), false;
  return true;
}

// Writes an image and verifies it on flash; one retry if the read-back doesn't match.
static bool writeImage(const Blob& img, int kind, const uint8_t hash[32], int p0, int span, String& err) {
  for (int attempt = 0; attempt < 2; attempt++) {
    const esp_partition_t* target = kind == U_FLASH ? esp_ota_get_next_update_partition(nullptr) : fsPartition();
    if (!writeOnce(img, kind, p0, span, err)) return false;
    if (flashMatches(target, img.len, hash)) return true;
    log_e("Read-back of the new %s didn't match (try %d)", kind == U_FLASH ? "firmware" : "web files", attempt + 1);
    if (kind == U_FLASH) esp_ota_set_boot_partition(esp_ota_get_running_partition());  // don't boot it
  }
  return err = "The written image didn't verify", false;
}

static void installTaskWork() {
  String fw, fs, fwSig, fsSig, fwDig, fsDig, fwSha, fsSha, tag, msg;
  {
    Guard g;
    fw = fwUrl;
    fs = fsUrl;
    fwSig = fwSigUrl;
    fsSig = fsSigUrl;
    fwDig = fwDigest;
    fsDig = fsDigest;
    fwSha = fwShaUrl;
    fsSha = fsShaUrl;
    tag = latest;
  }
  Blob fwImg, fsImg;
  uint8_t fwHash[32], fsHash[32];
  bool ok = fetch(fw, fwImg, 8u << 20, 0, fs.isEmpty() ? 50 : 30, msg) &&
            checksumOk(fwImg, fwDig, fwSha, "firmware", fwHash, msg) && signatureOk(fwImg, fwSig, "firmware", msg) &&
            (fs.isEmpty() || (fetch(fs, fsImg, 12u << 20, 30, 20, msg) &&
                              checksumOk(fsImg, fsDig, fsSha, "web files", fsHash, msg) &&
                              signatureOk(fsImg, fsSig, "web files", msg)));
  if (ok && fsImg.len && fsPartition() && fsImg.len > fsPartition()->size) {
    ok = false;  // built for the 32 MB layout; this radio still has the old one (it changes only over USB)
    msg = "These web files need the new flash layout: update this radio once over USB (pio run -t upload)";
  }
  if (ok && fsImg.len) {
    // Keep your files (stations, accounts, certificates, clips…) in memory while the filesystem
    // image is replaced, then put them back.
    Kept kept = keepUserData();
    if (!kept.ok) {
      ok = false;
      msg = "Not enough memory to keep your files safe while the web files are replaced: nothing was changed. Restart the radio and try again";
    } else {
      settings::pauseFiles(true);
      delay(1000);  // requests already reading or writing a file finish first
      LittleFS.end();
      ok = writeImage(fsImg, U_SPIFFS, fsHash, 50, 20, msg);
      LittleFS.begin(true);
      settings::pauseFiles(false);
      if (!restoreUserData(kept)) log_e("fwupdate: some of your files couldn't be put back: restore a backup if anything's missing");
      if (!ok) msg = "Web files update failed: " + msg;
    }
  }
  if (ok) {
    ok = writeImage(fwImg, U_FLASH, fwHash, fsImg.len ? 70 : 50, fsImg.len ? 30 : 50, msg);
    if (!ok) msg = "Firmware update failed: " + msg;
  }
  if (ok) {
    progress = 100;
    rollback::markPending(tag);  // goes back by itself if this version won't start properly
    {
      Guard g;
      message = "Installed — restarting";
    }
    delay(1500);
    ESP.restart();
  }
  {
    Guard g;
    message = msg + ". The radio is still on " FW_VERSION ".";
    failedTag = latest;
    installErr = "Update to " + latest + " failed: " + msg + ".";
  }
  Preferences p;
  p.begin("fw", false);
  p.putString("bad", failedTag);
  p.end();
  done = true;
}
static void installTask(void*) {
  installTaskWork();
  vTaskDelete(nullptr);  // the work's locals are gone by now: a task that deletes itself never runs its own destructors
}

void begin() {
  lock = xSemaphoreCreateMutex();
  mem::mustStart(lock, "firmware updates (lock)");
  Preferences p;
  p.begin("fw", true);
  autoInstall = p.getBool("auto", true);
  if (p.isKey("chan")) channel = p.getUChar("chan", 0) ? shantyman::UpdateChannel::Dev : shantyman::UpdateChannel::Stable;
  failedTag = p.getString("bad", "");
  p.end();
  if (rollback::badVersion().length()) failedTag = rollback::badVersion();
}
void setAuto(bool on) {
  autoInstall = on;
  Preferences p;
  p.begin("fw", false);
  p.putBool("auto", on);
  p.end();
  touchState(false);
}
bool autoOn() { return autoInstall; }
void setChannel(bool dev) {
  {
    Guard g;
    channel = dev ? shantyman::UpdateChannel::Dev : shantyman::UpdateChannel::Stable;
    available = automatic = false;  // what was offered belongs to the other channel
    latest = "";
    message = "";
  }
  Preferences p;
  p.begin("fw", false);
  p.putUChar("chan", dev ? 1 : 0);
  p.end();
  requestedCheck = true;
  touchState(false);
}
String lastError() {
  Guard g;
  return installErr;
}
void clearError() {
  Guard g;
  installErr = "";
}

// Quiet time for an automatic install: 3–5 am local time, radio off, clock set.
static bool quietTime() {
  time_t t = time(nullptr);
  if (t < 1700000000 || state.power) return false;
  struct tm lt;
  localtime_r(&t, &lt);
  return lt.tm_hour >= 3 && lt.tm_hour < 5;
}
void checkNow() { requestedCheck = true; }
void install() { requestedInstall = true; }
bool installing() { return phase == Phase::Installing; }

void loop(uint32_t now) {
  if (done.exchange(false)) {
    phase = Phase::Idle;
    lastCheck = now;
    everChecked = true;
    touchState(false);
  }
  if (phase != Phase::Idle) {
    static int lastP = -1;
    if (progress != lastP) {
      lastP = progress;
      touchState(false);
    }
    return;
  }
  if (!netlink::up()) return;
  if (autoInstall && !requestedInstall) {
    bool ready;
    {
      Guard g;
      ready = available && automatic && !fwUrl.isEmpty() && latest != failedTag;
    }
    if (ready && quietTime()) {
      log_event("fw: installing %s automatically", latest.c_str());
      requestedInstall = true;
    }
  }
  if (requestedInstall) {
    requestedInstall = false;
    bool ready;
    {
      Guard g;
      ready = available && !fwUrl.isEmpty();
    }
    if (!ready) return;
    phase = Phase::Installing;
    progress = 0;
    {
      Guard g;
      message = "Installing " + latest + "…";
    }
    dial::park();
    touchState(false);
    if (xTaskCreatePinnedToCore(installTask, "fwinstall", 12288, nullptr, 1, nullptr, 0) != pdPASS) phase = Phase::Idle;
    return;
  }
  // Check shortly after startup, then every 6 hours (so a release is known before the quiet time).
  bool due = (!everChecked && now > 60000) || (everChecked && now - lastCheck > 6UL * 3600 * 1000);
  if (requestedCheck || due) {
    requestedCheck = false;
    everChecked = true;
    lastCheck = now;
    phase = Phase::Checking;
    touchState(false);
    if (xTaskCreatePinnedToCore(checkTask, "fwcheck", 10240, nullptr, 1, nullptr, 0) != pdPASS) phase = Phase::Idle;
  }
}

void addStatus(JsonObject o) {
  Guard g;
  o["version"] = FW_VERSION;
  o["latest"] = latest;
  o["available"] = available;
  o["notes"] = notes;
  o["message"] = phase == Phase::Checking ? String("Checking…") : message;
  o["phase"] = phase == Phase::Installing ? "installing" : phase == Phase::Checking ? "checking" : "idle";
  o["progress"] = progress.load();
  o["auto"] = autoInstall;
  o["channel"] = channel == shantyman::UpdateChannel::Dev ? "dev" : "stable";
}

}  // namespace fwupdate
