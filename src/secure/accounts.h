#pragma once
// People who use the radio: accounts (sign-in name, password, role) and profiles.
// An account can own several profiles (Dad, Kids, Workout…); a signed-in screen picks one or
// more of them. Favorites merge across the picked profiles; display settings come from the
// first one. Guests have a session but no account.
//
// Stored in LittleFS: /accounts.json (accounts, profile names), /profiles/<id>.json (each
// profile's settings and favorites), /sessions.json (signed-in screens, token hashes only).
// Passwords: PBKDF2-HMAC-SHA256 with a random salt per account.
#include <Arduino.h>
#include <ArduinoJson.h>

#include <map>

#include <string>
#include <vector>

#include "link_proto.h"

namespace accounts {

struct Session {
  std::string account;                // "" for a guest
  std::string link;                   // guests: the named guest link they came in with ("" = the daily code)
  shantyman::Role role = shantyman::Role::Guest;
  std::vector<std::string> profiles;  // active profile ids, first = primary
  uint32_t expires = 0;               // epoch seconds (0 = until the clock is set)
  std::string agent;                  // the browser it was made in (User-Agent, shortened)
  uint32_t created = 0, seen = 0;     // epoch seconds
};

void load();
bool needsSetup();  // no accounts yet: the first one made becomes the admin

// Accounts
bool create(const std::string& name, const std::string& password, shantyman::Role role, std::string& err);
bool checkPassword(const std::string& name, const std::string& password);
bool setPassword(const std::string& name, const std::string& password, std::string& err);
bool setRole(const std::string& name, shantyman::Role role, std::string& err);
bool remove(const std::string& name, std::string& err);  // the last admin can't be removed
shantyman::Role roleOf(const std::string& name);
void listJson(JsonArray out);

// Sessions (raw token goes in the cookie; only its hash is kept)
std::string startSession(const std::string& account, shantyman::Role role, uint32_t hours, const std::string& agent = "",
                         const std::string& link = "", uint32_t expiresAt = 0);  // expiresAt: if sooner than hours
void endGuestSessions(bool namedLinksToo);  // the daily code's guests, and optionally every guest
void endLinkSessions(const std::string& link);  // guests who came in through one named link
bool session(const std::string& token, Session& out);
void endSession(const std::string& token);
void endSessionsOf(const std::string& account);
void endSessionsOfExcept(const std::string& account, const std::string& keepToken);  // e.g. after changing your password
bool setActiveProfiles(const std::string& token, const std::vector<std::string>& ids, const std::map<std::string, std::string>& pins,
                       std::string& err);  // pins: profile id → PIN, for PIN-protected ones
// Signed-in devices: [{id, account, agent, created, seen, current}] — one account's, or everyone's.
void sessionsJson(const std::string& account, bool all, const std::string& currentToken, JsonArray out);
// Sign one device out by its id; only your own unless you're an admin.
bool endSessionById(const std::string& id, const std::string& requester, bool admin, std::string& err);

// Recovery (the board's BOOT button held at start-up): set an admin's password, making the
// account (as admin) if it doesn't exist. Signs that account out everywhere.
bool recoverAdmin(const std::string& name, const std::string& password, std::string& err);

// Backup: accounts (salted hashes), profile names and per-profile data. Restoring replaces them
// and signs everyone out.
void exportJson(JsonObject out);
bool importJson(JsonVariantConst in);

// Profiles of an account
void profilesJson(const std::string& account, JsonArray out);  // [{id, name, color}]
bool addProfile(const std::string& account, const std::string& name, std::string& id, std::string& err);
// A profile's type: admin, member or limited (never more than its account). Limited ones play and
// pick, keep favourites, and turn it up to maxVol.
bool profileLimited(const std::string& id, int* maxVol = nullptr);
bool setProfileType(const std::string& account, const std::string& id, shantyman::Role type, int maxVol, std::string& err);
bool renameProfile(const std::string& account, const std::string& id, const std::string& name, const std::string& color,
                   std::string& err);
bool removeProfile(const std::string& account, const std::string& id, std::string& err);
// Optional PIN per profile (4–8 digits): needed to pick the profile on a screen that doesn't have
// it yet, and to link Alexa or Google to it. Changing it takes the current PIN; admins can reset
// it. "" removes it. Five wrong PINs lock the profile for five minutes.
bool setProfilePin(const std::string& account, const std::string& id, const std::string& pin, const std::string& current, bool admin,
                   std::string& err);
bool unlockProfile(const std::string& account, const std::string& id, const std::string& pin, std::string& err);

// Per-profile data
String prefs(const std::string& id);                        // display settings JSON ("{}" if none)
bool setPrefs(const std::string& id, const String& json);   // ≤ 8 KB
std::vector<uint32_t> favorites(const std::string& id, const char* band);
bool toggleFavorite(const std::string& id, const char* band, uint32_t khz);  // true if now a favorite

// What a screen's active profiles add to the state: names and merged favorites.
// {"account":"Ryan","profiles":[{id,name,color}],"active":[ids],"fav":{"AM":[…],"FM":[…],"SW":[…]}}
String personalJson(const Session& s);
// Adds ownerName to each {owner} item in a scene or mode list, so screens can say whose it is.
void nameOwners(JsonVariant list);

}  // namespace accounts
