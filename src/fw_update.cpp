#include "fw_update.h"

#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <LittleFS.h>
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
          if (n == "firmware.bin") fw = (const char*)(a["browser_download_url"] | "");
          if (n == "littlefs.bin") fs = (const char*)(a["browser_download_url"] | "");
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

// Files on the filesystem that belong to you, not to the app: kept across updates.
static const char* const USER_FILES[] = {"/stations.json", "/calibration.json", "/profiles.json", "/health.json",
                                         "/controls.json"};
static constexpr int N_USER = sizeof USER_FILES / sizeof USER_FILES[0];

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
    // Keep user files in memory while the filesystem image is replaced, then put them back.
    String saved[N_USER];
    bool had[N_USER] = {false};
    for (int i = 0; i < N_USER; i++) {
      File f = LittleFS.open(USER_FILES[i], "r");
      if (f) {
        saved[i] = f.readString();
        had[i] = true;
        f.close();
      }
    }
    // ...and any announcement clips you recorded.
    std::vector<String> clipNames;
    std::vector<std::vector<uint8_t>> clips;
    File dir = LittleFS.open("/announce/custom");
    for (File c = dir ? dir.openNextFile() : File(); c; c = dir.openNextFile()) {
      clipNames.push_back(String("/announce/custom/") + c.name());
      std::vector<uint8_t> bytes(c.size());
      c.read(bytes.data(), bytes.size());
      clips.push_back(std::move(bytes));
    }
    httpUpdate.onProgress([](int cur, int total) { progress = total ? cur * 40 / total : 0; });
    LittleFS.end();
    t_httpUpdate_return r = httpUpdate.updateSpiffs(tls, fs);
    LittleFS.begin(true);
    for (int i = 0; i < N_USER; i++) {
      if (!had[i]) continue;
      File f = LittleFS.open(USER_FILES[i], "w");
      if (f) {
        f.print(saved[i]);
        f.close();
      }
    }
    if (!clipNames.empty()) {
      LittleFS.mkdir("/announce");
      LittleFS.mkdir("/announce/custom");
    }
    for (size_t i = 0; i < clipNames.size(); i++) {
      File f = LittleFS.open(clipNames[i], "w");
      if (f) {
        f.write(clips[i].data(), clips[i].size());
        f.close();
      }
    }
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
  }
  done = true;
  vTaskDelete(nullptr);
}

void begin() { lock = xSemaphoreCreateMutex(); }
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
  // Check shortly after startup, then daily.
  bool due = (!everChecked && now > 60000) || (everChecked && now - lastCheck > 24UL * 3600 * 1000);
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
}

}  // namespace fwupdate
