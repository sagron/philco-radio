#pragma once
// What happens to the radio's settings when its firmware or web files change (docs/SETTINGS.md).
// Everything saved is listed in settings_registry.h as Backup, Carry or Drop; this works from that
// list:
//   - the backup file is every Backup setting and file as it is (exportJson), and restoring it
//     writes them back for the radio to start with (importJson), so a restore is the same as an
//     update from the version that made the backup;
//   - an update of the web files keeps every Backup and Carry file (eachKeptFile);
//   - the radio keeps its own copy of those files in its downloads space, which no update or USB
//     flash touches, and puts them back at start if the web files were replaced over USB;
//   - a settings version, so a change that needs a step to carry older settings forward runs it
//     once (STEPS in settings.cpp).
#include <Arduino.h>
#include <ArduinoJson.h>

#include <functional>

#include "settings_keep.h"  // the registry, and which class a setting or file is in

namespace settings {

// The settings format this firmware writes. Raise it only with a step in STEPS (settings.cpp)
// that brings older settings forward; a setting that's only added needs neither.
constexpr uint16_t VERSION = 1;

// At start: after the file systems are up, before anything reads its settings.
void begin();

// Every Backup and Carry file there is now (what an update of the web files keeps).
void eachKeptFile(const std::function<void(const String& path)>& fn);
// While the web files are replaced: the radio's own copy waits (it reads the same files).
void holdCopy();
void releaseCopy();

// The backup file: "settingsVersion", "nvs" {namespace: {key: [type, value]}}, and the files:
// "json" {path: value}, "text" {path: "..."}, "b64" {path: "..."}.
void exportJson(JsonObject o);
// Writes a backup's settings and files (Backup ones only); the radio should restart straight
// after, so nothing in memory is saved over them. False (and nothing written) if the backup
// would leave the radio unusable, e.g. with no accounts.
bool importJson(JsonObjectConst o, String& err);

String notice();     // "" or something the admin should know (for the app's alerts)
void clearNotice();

}  // namespace settings
