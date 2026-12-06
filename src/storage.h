#pragma once
// Where downloads live (extra voices and sound packs, src/downloads.cpp): the SD card if one is
// fitted, otherwise the "extras" space in the radio's own flash (13 MB on the 32 MB board, none on
// the 16 MB DEV-KIT). Firmware and web-file updates never touch either. The web files and your
// settings stay in the main file system (LittleFS) whatever happens here.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>

#include <functional>

namespace storage {

enum class Where : uint8_t { None, Card, Radio };

void begin();
void loop(uint32_t now);

Where target();                // where new downloads go
fs::FS* fsFor(Where w);        // nullptr if that place isn't available
const char* name(Where w);     // "card", "radio" (for the app)
const char* label(Where w);    // "the SD card", "the radio" (for messages)
int64_t freeBytes(Where w);    // -1 if not known yet
// Each available place, the card first.
void each(const std::function<void(Where, fs::FS&)>& fn);
// After writing or deleting files: free space is counted again.
void spaceChanged(Where w);
// Changes whenever a place comes or goes (cached lists of what's installed refresh on it).
uint32_t changes();

void addStatus(JsonObject o);

// From the app (admins): look for a card again, take it out safely, or erase it. These run in the
// background; addStatus says how it went.
void cardCheck();
void cardEject();
void cardFormat();

}  // namespace storage
