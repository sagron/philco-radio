#include "fw_update.h"

#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include <atomic>
#include <vector>

#include "app_state.h"
#include "ca_bundle.h"
#include "config.h"
#include "dial.h"
#include "extras.h"

namespace fwupdate {

enum class Phase : uint8_t { Idle, Checking, Installing };
static std::atomic<Phase> phase{Phase::Idle};
static String latest, notes, fwUrl, fsUrl, message;
static bool available = false;
static uint32_t lastCheck = 0;   // millis
static bool everChecked = false;
static std::atomic<int> progress{0};  // 0..100 while installing
static std::atomic<bool> done{false};
static bool requestedCheck = false, requestedInstall = false;
// Automatic updates: install a new release by itself at night while the radio is off.
static bool autoInstall = true;
static String failedTag;  // a release that failed to install isn't retried automatically
// Each board installs its own build from the release.
#if defined(PHILCO_SECURE)
static const char* FW_ASSET = "firmware.bin";
static const char* FS_ASSET = "littlefs.bin";
#else
static const char* FW_ASSET = "firmware-s3.bin";
static const char* FS_ASSET = "littlefs-s3.bin";
#endif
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

static void checkTask(void*) {
  WiFiClientSecure tls;
  secure(tls);
  HTTPClient http;
  http.setUserAgent("PhilcoRadio/" FW_VERSION);
  http.setTimeout(15000);
  String msg, tag, body, fw, fs;
  if (http.begin(tls, FW_RELEASES_API)) {
    http.addHeader("Accept", "application/vnd.github+json");
    int code = http.GET();
    if (code == 200) {
      JsonDocument filter;
      filter["tag_name"] = true;
      filter["body"] = true;
      filter["assets"][0]["name"] = true;
      filter["assets"][0]["browser_download_url"] = true;
      JsonDocument doc;
      if (!deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter))) {
        tag = (const char*)(doc["tag_name"] | "");
        body = (const char*)(doc["body"] | "");
        if (body.length() > 400) body = body.substring(0, 400) + "…";
        for (JsonObject a : doc["assets"].as<JsonArray>()) {
          String n = a["name"] | "";
          if (n == FW_ASSET) fw = (const char*)(a["browser_download_url"] | "");
          if (n == FS_ASSET) fs = (const char*)(a["browser_download_url"] | "");
        }
        if (tag.isEmpty() || fw.isEmpty()) msg = "Latest release has no firmware file";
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
  {
    Guard g;
    if (msg.isEmpty()) {
      latest = tag;
      notes = body;
      fwUrl = fw;
      fsUrl = fs;
      available = philco::versionNewer(tag.c_str(), FW_VERSION);
      message = available ? "Version " + tag + " is available" : "Up to date";
    } else {
      message = msg;
    }
  }
  done = true;
  vTaskDelete(nullptr);
}

// Files on the filesystem that belong to you, not to the app: kept across updates of the web
// files (a new filesystem image would wipe them).
static const char* const USER_FILES[] = {"/stations.json", "/calibration.json", "/profiles.json", "/health.json",
                                         "/controls.json", "/accounts.json", "/sessions.json"};
static const char* const USER_DIRS[] = {"/announce/custom", "/profiles", "/tls"};

Kept keepUserData() {
  Kept k;
  auto keep = [&](const String& path) {
    File f = LittleFS.open(path, "r");
    if (!f || f.isDirectory()) return;
    std::vector<uint8_t> bytes(f.size());
    f.read(bytes.data(), bytes.size());
    f.close();
    k.files.emplace_back(path, std::move(bytes));
  };
  for (const char* p : USER_FILES) keep(p);
  for (const char* d : USER_DIRS) {
    File dir = LittleFS.open(d);
    for (File c = dir ? dir.openNextFile() : File(); c; c = dir.openNextFile()) {
      String path = String(d) + "/" + c.name();
      c.close();
      keep(path);
    }
  }
  return k;
}

void restoreUserData(const Kept& k) {
  for (auto& f : k.files) {
    // make the folders first (e.g. /announce/custom)
    for (int s = f.first.indexOf('/', 1); s > 0; s = f.first.indexOf('/', s + 1)) LittleFS.mkdir(f.first.substring(0, s));
    File w = LittleFS.open(f.first, "w");
    if (w) {
      w.write(f.second.data(), f.second.size());
      w.close();
    }
  }
}

static void installTask(void*) {
  String fw, fs, msg;
  {
    Guard g;
    fw = fwUrl;
    fs = fsUrl;
  }
  WiFiClientSecure tls;
  secure(tls);
  httpUpdate.rebootOnUpdate(false);
  httpUpdate.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);  // GitHub redirects to its file host
  bool ok = true;

  if (!fs.isEmpty()) {
    // Keep your files (stations, accounts, certificates, clips…) in memory while the filesystem
    // image is replaced, then put them back.
    Kept kept = keepUserData();
    httpUpdate.onProgress([](int cur, int total) { progress = total ? cur * 40 / total : 0; });
    LittleFS.end();
    t_httpUpdate_return r = httpUpdate.updateSpiffs(tls, fs);
    LittleFS.begin(true);
    restoreUserData(kept);
    if (r != HTTP_UPDATE_OK) {
      ok = false;
      msg = "Web files update failed: " + httpUpdate.getLastErrorString();
    }
  }
  if (ok) {
    httpUpdate.onProgress([](int cur, int total) { progress = 40 + (total ? cur * 60 / total : 0); });
    t_httpUpdate_return r = httpUpdate.update(tls, fw);
    if (r != HTTP_UPDATE_OK) {
      ok = false;
      msg = "Firmware update failed: " + httpUpdate.getLastErrorString();
    }
  }
  if (ok) {
    progress = 100;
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
  }
  done = true;
  vTaskDelete(nullptr);
}

void begin() {
  lock = xSemaphoreCreateMutex();
  Preferences p;
  p.begin("fw", true);
  autoInstall = p.getBool("auto", true);
  p.end();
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
  if (WiFi.status() != WL_CONNECTED) return;
  if (autoInstall && !requestedInstall) {
    bool ready;
    {
      Guard g;
      ready = available && !fwUrl.isEmpty() && latest != failedTag;
    }
    if (ready && quietTime()) {
      log_i("fw: installing %s automatically", latest.c_str());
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
}

}  // namespace fwupdate
