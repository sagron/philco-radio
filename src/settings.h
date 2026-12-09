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

// Saving the settings files (all on LittleFS; tools/check_settings.py checks every path given
// here is in settings_registry.h). Each is written to path.tmp and renamed over the old file, so a
// power cut, a full file system or a short write leaves the old one. A JSON document that ran out
// of memory while it was filled (it would be missing whatever didn't fit) isn't saved at all, nor
// is a file that couldn't be read for lack of memory (see loadJson). False if nothing was saved;
// it's logged.
bool saveJson(const char* path, const JsonDocument& doc);
bool saveJson(const char* path, JsonVariantConst v);  // part of a document already known to be whole
bool saveFile(const char* path, const uint8_t* data, size_t n);
bool saveFile(const char* path, const String& text);
// Reads a settings file. Missing, or not JSON: that error, and the caller goes on with its
// defaults. Out of memory: the file is left alone and not saved over until the radio restarts,
// since what's in it wasn't loaded and saving the defaults now would lose it.
DeserializationError loadJson(const char* path, JsonDocument& doc);
// Reads a whole text file. Missing, or Failed (couldn't all be read, e.g. for lack of memory;
// it's logged): out is "" then, and a short read is never passed off as the file.
enum class Read { Ok, Missing, Failed };
Read readText(const char* path, String& out);
// Puts a file back exactly as it was, whole or not at all (after the web files were replaced).
bool putFile(const String& path, const uint8_t* data, size_t n);
// Puts one file back from the radio's own copy. False if there's no copy of it, or it won't go.
bool fromCopy(const String& path);

// Every Backup and Carry file there is now (what an update of the web files keeps).
void eachKeptFile(const std::function<void(const String& path)>& fn);
// While the web files are replaced: the radio's own copy waits (it reads the same files).
void holdCopy();
void releaseCopy();
// While an update replaces the web files the file system is taken away for a moment: saves,
// uploads and file requests are refused until it's back (they'd use a file system that's gone).
void pauseFiles(bool paused);
bool filesPaused();

// The backup file: "settingsVersion", "nvs" {namespace: {key: [type, value]}}, and the files:
// "json" {path: value}, "text" {path: "..."}, "b64" {path: "..."}. False if any of it couldn't be
// read or didn't fit in memory: there's no backup then, rather than one with something missing.
bool exportJson(JsonObject o);
// Writes a backup's settings and files (Backup ones only); the radio should restart straight
// after, so nothing in memory is saved over them. False (and nothing written) if the backup
// would leave the radio unusable, e.g. with no accounts.
bool importJson(JsonObjectConst o, String& err);

String notice();     // "" or something the admin should know (for the app's alerts)
void clearNotice();

}  // namespace settings
