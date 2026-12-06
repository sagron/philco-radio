#pragma once
// A profile's own versions of the radio's moods, light looks and sound profiles, and its own
// default look and sound. Only what it changed is kept, setting by setting, so each setting can go
// back to the radio's on its own. One file per profile: /ovr/<profile id>.json
//
//   {"mood":  {"<mood id>":  {"scene":…, "music":…, "value":…, "volume":…, "profile":…, "sleep":…, "vis":…}},
//    "scene": {"<scene id>": {"bright":…, "drawer":…, "drawerBright":…, "colors":…, "fx":…, "amt":…, "spd":…, "<glow>":{…}}},
//    "sound": {"<profile name>": {"treble":…, "bass":…, "sub":…}},
//    "sceneDefault": "<scene id>", "soundDefault": "<profile name>"}
//
// Its lock is a leaf: nothing here calls into moods, scenes or accounts, so they may call in while
// holding their own.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace ovr {

void begin();
// The profile's changes (an empty object if none).
void get(const String& pid, JsonDocument& out);
// One item's changes, replacing what was kept for it (an empty object removes it).
void setItem(const String& pid, const char* kind, const String& key, JsonObjectConst fields);
// The profile's default look ("sceneDefault") or sound ("soundDefault"); "" goes back to the radio's.
void setDefault(const String& pid, const char* which, const String& value);
// Back to the radio's: one setting of an item, the whole item (field ""), or a default
// (kind "default", key "sceneDefault"/"soundDefault"). False if there was nothing to reset.
bool reset(const String& pid, const char* kind, const String& key, const char* field);
// A sound profile was renamed or removed (to ""): its changes follow it or go.
void renameSound(const String& from, const String& to);
void drop(const String& pid);  // the profile is gone
void exportJson(JsonObject out);       // backups: {"<pid>": {…}}
void importJson(JsonObjectConst in);

}  // namespace ovr
