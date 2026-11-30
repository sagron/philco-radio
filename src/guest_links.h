#pragma once
// Named guest links that outlast the daily guest code: "Grandma", "Babysitter", a printed card
// for the kitchen. Each has its own code, an optional expiry date, and can be removed on its own.
// Guests who came in through one are signed in until it expires (at most 90 days at a time) or is
// removed; the daily code changing doesn't touch them. Kept in /guestlinks.json; managed by
// admins through /api/guestlinks.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <vector>

namespace guestlinks {

constexpr size_t MAX_LINKS = 20;

void load();
String match(const char* key);          // id of the live link with this code ("" if none)
bool exists(const String& id);          // still there and not expired
uint32_t expiresOf(const String& id);   // epoch seconds, 0 = never
String add(const String& name, int days, String& err);  // days 0 = never expires; returns id
bool remove(const String& id);
void listJson(JsonArray out);           // with codes: for admins only
std::vector<String> pruneExpired(uint32_t now);  // removes expired links, returns their ids

}  // namespace guestlinks
