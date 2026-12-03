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
std::vector<String> pruneExpired(uint32_t now);  // removes expired links and guest codes, returns their ids

// Guest QR codes: a new one each time a screen shows the QR, good for state.guestHours from when
// it was issued (changing that setting moves every code's end; 0 hours: they don't run out, and the
// QR keeps showing the newest code). The radio keeps each one's id,
// code, issue time and which screen asked; guests signed in through one stay until it runs out.
// Issued before the radio knows the time, a code counts from the radio's start (and switches to
// the clock once it has it; such a code doesn't survive a restart).
constexpr size_t MAX_CODES = 50;  // shantyman::GuestCodes::MAX
struct Issued {
  String id, key;
  uint32_t expires;              // epoch seconds, 0 = no end or not known yet
  std::vector<String> dropped;   // older codes pushed out by the cap: sign their guests out
};
Issued issueCode(const String& by);
std::vector<String> clearCodes();       // every code, e.g. "sign out all guests": returns their ids
void codesJson(JsonArray out);          // no codes in it: for the guest list

}  // namespace guestlinks
