#pragma once
// The radio's log, for the admin's Diagnostics page — once the radio is in the cabinet, its USB
// port is out of reach. The last 300 lines are kept in memory; with an SD card fitted, a copy can
// also be kept on the card (/logs, up to a set size, oldest dropped first), which survives
// restarts. How much detail is logged is a setting too.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>
#include <esp_log.h>

#include <functional>

namespace logbuf {

// How much is logged (serial, the app's view and the card alike).
//   Error: errors only. Warn (the default): warnings and errors. Info: everything.
// Events (log_event: setting up, registering, configuration changes) come through at every level.
enum class Level : uint8_t { Error = 1, Warn = 2, Info = 3 };
constexpr const char* EVENT_TAG = "event";

void begin();
void add(const char* line);         // also usable directly
void linesJson(JsonArray out);      // oldest first
void diagJson(JsonObject out);      // uptime, memory, Wi-Fi, reset reason, version, log settings
// From the app (admins): {level: "error"|"warn"|"info", sd: bool, sdMB: 1..1024}. Saved.
bool configure(JsonVariantConst d, String& err);
// The log files on the SD card, oldest first (fn returns false to stop). Nothing if there's no card.
void eachSavedFile(const std::function<bool(File&)>& fn);

}  // namespace logbuf

// Something worth keeping whatever the log level: the radio being set up, registered or
// reconfigured (not the everyday comings and goings).
#define log_event(format, ...) ESP_LOGI(logbuf::EVENT_TAG, format, ##__VA_ARGS__)
