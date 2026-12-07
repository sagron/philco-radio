#pragma once
// Downloads: extra announcer voices now, other sound packs later, from a library on the web (a
// catalog, index.json, with the files beside it). They go on the SD card if one is fitted, otherwise
// in the radio's own extras space (src/storage.cpp), and updates never touch them. The built-in
// voices, the weather clips, the web files and the displays' own effects and scenes stay in the web
// files; scene videos are downloaded by each display itself (data/scapes.js), not here.
//
// The catalog:
//   { "version": 1, "packs": [ { "id": "af_sky", "kind": "voice", "name": "Sky (American)",
//       "about": "…", "version": "2", "files": [ { "path": "voices/af_sky/am.mp3", "bytes": 21044,
//       "sha256": "…" } ] } ] }
// Paths are relative to the library; every file is checked against its size and SHA-256 before it's
// kept. A voice's files are named by clip id (am.mp3, fm.mp3, wx-tornado-warning.mp3…); any it
// leaves out come from the built-in voice.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>

namespace downloads {

void begin();
void addStatus(JsonObject o);

void refresh();                    // read the catalog again
bool install(const char* id);      // queue a pack (or update one); false if it's not in the catalog
bool remove(const char* id);       // false if it isn't installed
void cancel();                     // stop the download running now and drop the queue
bool setLibrary(const char* url);  // "" = the default; false if the address isn't acceptable

// Downloaded voices, for the announcer.
bool hasVoice(const char* id);
// The file for a clip in a downloaded voice: its file system, or nullptr if it isn't there.
fs::FS* voiceClip(const char* voice, const char* clip, String& path, const char* ext = ".mp3");
void addVoices(JsonArray a);  // { id, name, downloaded: true } for each

}  // namespace downloads
