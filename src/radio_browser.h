#pragma once
// Radio Browser (https://www.radio-browser.info): free, keyless directory of internet
// radio streams. Stations are saved by UUID; the current stream URL is fetched at play
// time so a broadcaster moving its stream doesn't break the dial.
#include <Arduino.h>

namespace radiobrowser {

// Look up a station by UUID. Returns false if not found or offline.
bool resolve(const String& uuid, String& urlOut, String& nameOut, bool& lastCheckOk);

// Search by name: up to `max` working results, most-clicked first. Returns how many.
int search(const String& name, String* urlsOut, int max, String* firstNameOut = nullptr);

// Search by genre tag ("jazz", "dance"): the most-listened working stations, skipping the first
// `skip` (for "another one"). Returns how many.
int searchTag(const String& tag, String* urlsOut, int max, String* firstNameOut = nullptr, int skip = 0);

// The directory's logo for a stream URL it returned lately ("" if none).
String logoFor(const String& url);

// First search result (kept for callers that want one).
bool searchByName(const String& name, String& urlOut, String& nameOut, bool& lastCheckOk);

}  // namespace radiobrowser
