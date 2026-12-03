// Album art and station logos, fetched by the radio and served from its own address.
//
// The pages are HTTPS, and a lot of artwork is plain HTTP (the WiiM's own server for USB and library
// tracks, many media servers, many stations), which browsers quietly refuse to show on a secure
// page. So the radio downloads each new picture once, keeps it in memory, and the display shows
// /api/art?v=<id>. Only the picture for what's playing now is ever fetched, never an address a page
// asks for, so the endpoint can't be used to make the radio fetch anything else.
#pragma once
#include <Arduino.h>

namespace art {
// From the network task: what should be showing now ("" for nothing). Downloads it if it changed
// (blocking, a few seconds at most).
void want(const String& url);
// What the pages should load: "/api/art?v=…" once fetched, the original https:// address if the
// fetch failed (a browser may still manage it), or "".
String pageUrl();
// For the web server: a copy of the picture and its type. False when there's none.
bool copy(uint8_t*& data, size_t& len, String& type);
}  // namespace art
