#pragma once
// Radio Browser (https://www.radio-browser.info): free, keyless directory of internet
// radio streams. Stations are saved by UUID; the current stream URL is fetched at play
// time so a broadcaster moving its stream doesn't break the dial.
#include <Arduino.h>

namespace radiobrowser {

// Look up a station by UUID. Returns false if not found or offline.
bool resolve(const String& uuid, String& urlOut, String& nameOut, bool& lastCheckOk);

// Search by name; takes the most-clicked working result.
bool searchByName(const String& name, String& urlOut, String& nameOut, bool& lastCheckOk);

}  // namespace radiobrowser
