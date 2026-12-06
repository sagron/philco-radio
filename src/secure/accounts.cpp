#include "overrides.h"
#include "accounts.h"

#include "light_scenes.h"
#include "moods.h"

#include <algorithm>

#include "app_state.h"
#include "guest_links.h"

#include <LittleFS.h>
#include <esp_random.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/sha256.h>
#include <time.h>

#include <map>

#include "hub_logic.h"

namespace accounts {

constexpr int ROUNDS = 20000;
constexpr int MAX_PROFILES = 8;

struct Account {
  std::string name, salt, hash;
  shantyman::Role role = shantyman::Role::Member;
  std::vector<std::string> profiles;
};
struct Profile {
  std::string name, color;
  std::string pinSalt, pinHash;  // optional PIN ("" = none), salted and stretched like passwords
  // Its type: admin, member or limited, never more than its account (Admin here = the account's
  // own). A limited one plays and picks, keeps favourites, and turns it up to maxVol.
  shantyman::Role type = shantyman::Role::Admin;
  uint8_t maxVol = 60;
};
static bool accountRole(shantyman::Role r) { return r == shantyman::Role::Admin || r == shantyman::Role::Member; }
// Wrong PINs: 5 in a row lock that profile for 5 minutes (counted per profile, not per screen).
struct PinTries {
  int fails = 0;
  uint32_t until = 0;  // millis
};
static std::map<std::string, PinTries> pinTries;

static SemaphoreHandle_t mu;
struct Lock {
  Lock() { xSemaphoreTake(mu, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(mu); }
};
static std::vector<Account> accts;
static std::map<std::string, Profile> profs;
static std::map<std::string, Session> sessions;  // token hash → session

static std::string randomHex(size_t bytes) {
  std::vector<uint8_t> b(bytes);
  esp_fill_random(b.data(), bytes);
  return shantyman::toHex(b.data(), bytes);
}
static std::string sha256Hex(const std::string& s) {
  uint8_t out[32];
  mbedtls_sha256((const unsigned char*)s.data(), s.size(), out, 0);
  return shantyman::toHex(out, 32);
}
static std::string hashPassword(const std::string& pw, const std::string& salt) {
  uint8_t out[32];
  mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const unsigned char*)pw.data(), pw.size(),
                                (const unsigned char*)salt.data(), salt.size(), ROUNDS, sizeof out, out);
  return shantyman::toHex(out, sizeof out);
}
static uint32_t nowEpoch() {
  time_t t = time(nullptr);
  return t > 1700000000 ? (uint32_t)t : 0;
}

// Write a JSON file so a power cut leaves the old one or the new one, never half of either
// (LittleFS renames over an existing file in one step).
static void writeAtomic(const char* path, JsonDocument& d) {
  String tmp = String(path) + ".tmp";
  File f = LittleFS.open(tmp, "w");
  if (!f) return;
  size_t n = serializeJson(d, f);
  f.close();
  if (!n) {
    LittleFS.remove(tmp);
    return;
  }
  if (!LittleFS.rename(tmp, path)) {  // a filesystem that won't rename over a file: replace it
    LittleFS.remove(path);
    if (!LittleFS.rename(tmp, path)) LittleFS.remove(tmp);
  }
}

static void saveAccounts() {
  JsonDocument d;
  JsonArray a = d["accounts"].to<JsonArray>();
  for (auto& x : accts) {
    JsonObject o = a.add<JsonObject>();
    o["name"] = x.name;
    o["role"] = shantyman::roleName(x.role);
    o["salt"] = x.salt;
    o["hash"] = x.hash;
    JsonArray p = o["profiles"].to<JsonArray>();
    for (auto& id : x.profiles) p.add(id);
  }
  JsonObject p = d["profiles"].to<JsonObject>();
  for (auto& kv : profs) {
    JsonObject o = p[kv.first].to<JsonObject>();
    o["name"] = kv.second.name;
    o["color"] = kv.second.color;
    if (!kv.second.pinHash.empty()) {
      o["pinSalt"] = kv.second.pinSalt;
      o["pinHash"] = kv.second.pinHash;
    }
    if (kv.second.type != shantyman::Role::Admin) o["type"] = shantyman::roleName(kv.second.type);
    o["maxVol"] = kv.second.maxVol;
  }
  writeAtomic("/accounts.json", d);
}

static void saveSessions() {
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  for (auto& kv : sessions) {
    // Daily-code guests aren't kept across restarts; named-link guests and accounts are.
    if (kv.second.account.empty() && kv.second.link.empty()) continue;
    JsonObject o = a.add<JsonObject>();
    o["h"] = kv.first;
    o["a"] = kv.second.account;
    if (!kv.second.link.empty()) o["l"] = kv.second.link;
    o["e"] = kv.second.expires;
    o["g"] = kv.second.agent;
    o["c"] = kv.second.created;
    o["s"] = kv.second.seen;
    JsonArray p = o["p"].to<JsonArray>();
    for (auto& id : kv.second.profiles) p.add(id);
  }
  writeAtomic("/sessions.json", d);
}

static Account* find(const std::string& name) {
  for (auto& a : accts)
    if (a.name == name) return &a;
  return nullptr;
}

void load() {
  if (!mu) mu = xSemaphoreCreateMutex();
  Lock l;
  accts.clear();
  profs.clear();
  sessions.clear();
  File f = LittleFS.open("/accounts.json", "r");
  if (f) {
    JsonDocument d;
    if (!deserializeJson(d, f)) {
      for (JsonObject o : d["accounts"].as<JsonArray>()) {
        Account a;
        a.name = (const char*)(o["name"] | "");
        shantyman::roleFromName(o["role"] | "member", a.role);
        if (!accountRole(a.role)) a.role = shantyman::Role::Member;
        a.salt = (const char*)(o["salt"] | "");
        a.hash = (const char*)(o["hash"] | "");
        // Profile ids name files: only ones the radio could have made (a restored backup is data).
        for (JsonVariant v : o["profiles"].as<JsonArray>()) {
          std::string id = (const char*)(v | "");
          if (shantyman::validProfileId(id)) a.profiles.push_back(id);
        }
        if (shantyman::validName(a.name) && a.salt.size() && a.hash.size()) accts.push_back(a);
      }
      for (JsonPair kv : d["profiles"].as<JsonObject>()) {
        std::string id = kv.key().c_str(), color = (const char*)(kv.value()["color"] | "#e8a33c");
        if (!shantyman::validProfileId(id)) continue;
        Profile& p = profs[id];
        p = {(const char*)(kv.value()["name"] | ""), shantyman::validHexColor(color) ? color : "#e8a33c",
             (const char*)(kv.value()["pinSalt"] | ""), (const char*)(kv.value()["pinHash"] | "")};
        shantyman::Role t = shantyman::Role::Admin;
        if (shantyman::roleFromName(kv.value()["type"] | "admin", t) && t != shantyman::Role::Guest) p.type = t;
        p.maxVol = constrain((int)(kv.value()["maxVol"] | 60), 5, 100);
      }
    }
    f.close();
  }
  File s = LittleFS.open("/sessions.json", "r");
  if (s) {
    JsonDocument d;
    if (!deserializeJson(d, s))
      for (JsonObject o : d.as<JsonArray>()) {
        Session x;
        std::string link = (const char*)(o["l"] | "");
        Account* a = find((const char*)(o["a"] | ""));
        if (a) {
          x.account = a->name;
          x.role = a->role;
        } else if (!link.empty() && guestlinks::exists(link.c_str())) {
          x.link = link;  // a guest from a named link that's still there
          x.role = shantyman::Role::Guest;
        } else {
          continue;
        }
        x.expires = o["e"] | 0;
        x.agent = (const char*)(o["g"] | "");
        x.created = o["c"] | 0;
        x.seen = o["s"] | 0;
        for (JsonVariant v : o["p"].as<JsonArray>()) {
          std::string id = (const char*)(v | "");
          if (shantyman::validProfileId(id) && x.profiles.empty()) x.profiles.push_back(id);  // one per screen
        }
        std::string h = (const char*)(o["h"] | "");
        if (h.size() == 64) sessions[h] = x;
      }
    s.close();
  }
  LittleFS.mkdir("/profiles");
}

bool needsSetup() {
  Lock l;
  return accts.empty();
}

static std::string newProfileLocked(const std::string& name) {
  std::string id = "p" + randomHex(4);
  static const char* colors[] = {"#e8a33c", "#6fa8ff", "#3fd67a", "#e0533d", "#c084fc", "#f2c94c"};
  profs[id] = {name, colors[profs.size() % 6]};
  return id;
}

bool create(const std::string& name, const std::string& pw, shantyman::Role role, std::string& err) {
  if (!shantyman::validName(name)) return err = "Names are 1–32 characters, no quotes.", false;
  if (!shantyman::validPassword(pw)) return err = "Passwords need at least 6 characters.", false;
  Lock l;
  if (find(name)) return err = "There's already an account with that name.", false;
  if (accts.empty()) role = shantyman::Role::Admin;  // the first account runs the place
  if (!accountRole(role)) return err = "Accounts are admins or members.", false;
  Account a;
  a.name = name;
  a.role = role;
  a.salt = randomHex(16);
  a.hash = hashPassword(pw, a.salt);
  a.profiles.push_back(newProfileLocked(name));
  accts.push_back(a);
  saveAccounts();
  return true;
}

bool checkPassword(const std::string& name, const std::string& pw) {
  std::string salt, hash;
  {
    Lock l;
    Account* a = find(name);
    if (!a) {
      hashPassword(pw, "no-such-account");  // same time either way
      return false;
    }
    salt = a->salt;
    hash = a->hash;
  }
  return shantyman::sameSecret(hashPassword(pw, salt), hash);
}

bool setPassword(const std::string& name, const std::string& pw, std::string& err) {
  if (!shantyman::validPassword(pw)) return err = "Passwords need at least 6 characters.", false;
  std::string salt = randomHex(16), h = hashPassword(pw, salt);
  Lock l;
  Account* a = find(name);
  if (!a) return err = "No such account.", false;
  a->salt = salt;
  a->hash = h;
  saveAccounts();
  return true;
}

static int adminCount() {
  int n = 0;
  for (auto& a : accts) n += a.role == shantyman::Role::Admin;
  return n;
}

bool setRole(const std::string& name, shantyman::Role role, std::string& err) {
  if (!accountRole(role)) return err = "Accounts are admins or members.", false;
  Lock l;
  Account* a = find(name);
  if (!a) return err = "No such account.", false;
  if (a->role == shantyman::Role::Admin && role != shantyman::Role::Admin && adminCount() == 1)
    return err = "Keep at least one admin.", false;
  a->role = role;
  for (auto& kv : sessions)
    if (kv.second.account == name) kv.second.role = role;
  saveAccounts();
  return true;
}

bool remove(const std::string& name, std::string& err) {
  Lock l;
  Account* a = find(name);
  if (!a) return err = "No such account.", false;
  if (a->role == shantyman::Role::Admin && adminCount() == 1) return err = "Keep at least one admin.", false;
  for (auto& id : a->profiles) {
    profs.erase(id);
    scenes::dropOwner(id.c_str());  // its own scenes and moods go with it, and its own versions of the radio's
    moods::dropOwner(id.c_str());
    ovr::drop(id.c_str());
    LittleFS.remove(("/profiles/" + id + ".json").c_str());
  }
  accts.erase(accts.begin() + (a - accts.data()));
  for (auto it = sessions.begin(); it != sessions.end();) it = it->second.account == name ? sessions.erase(it) : ++it;
  saveAccounts();
  saveSessions();
  return true;
}

shantyman::Role roleOf(const std::string& name) {
  Lock l;
  Account* a = find(name);
  return a ? a->role : shantyman::Role::Guest;
}

void listJson(JsonArray out) {
  Lock l;
  for (auto& a : accts) {
    JsonObject o = out.add<JsonObject>();
    o["name"] = a.name;
    o["role"] = shantyman::roleName(a.role);
    o["profiles"] = (int)a.profiles.size();
  }
}

std::string startSession(const std::string& account, shantyman::Role role, uint32_t hours, const std::string& agent,
                         const std::string& link, uint32_t expiresAt) {
  std::string tok = randomHex(32);
  Session s;
  s.account = account;
  s.link = link;
  s.role = role;
  s.agent = agent.substr(0, 160);
  uint32_t now = nowEpoch();
  s.created = s.seen = now;
  s.expires = now ? now + hours * 3600 : 0;
  if (expiresAt && now && expiresAt < s.expires) s.expires = expiresAt;
  Lock l;
  if (Account* a = find(account)) {
    s.role = a->role;
    if (!a->profiles.empty()) s.profiles.push_back(a->profiles[0]);
  }
  // Keep it tidy: drop expired sessions, and if there are too many, the least recently used
  // guest session (or, with no guests, the least recently used one), so a burst of guest QR
  // scans can't sign the household out.
  for (auto it = sessions.begin(); it != sessions.end();)
    it = (it->second.expires && now && it->second.expires < now) ? sessions.erase(it) : ++it;
  while (sessions.size() >= 64) {
    auto victim = sessions.end();
    for (auto it = sessions.begin(); it != sessions.end(); ++it) {
      if (victim == sessions.end()) { victim = it; continue; }
      bool g = it->second.account.empty(), vg = victim->second.account.empty();
      if ((g && !vg) || (g == vg && it->second.seen < victim->second.seen)) victim = it;
    }
    sessions.erase(victim);
  }
  sessions[sha256Hex(tok)] = s;
  if (!account.empty() || !link.empty()) saveSessions();
  return tok;
}

bool session(const std::string& tok, Session& out) {
  if (tok.size() != 64) return false;
  std::string h = sha256Hex(tok);
  Lock l;
  auto it = sessions.find(h);
  if (it == sessions.end()) return false;
  uint32_t now = nowEpoch();
  if (it->second.expires == 0 && now) {  // made before the clock was set: start counting now
    const std::string& link = it->second.link;
    uint32_t end = 0;
    if (link.rfind("c:", 0) == 0) {
      // A guest QR code: until the code runs out (it has its real date now), not the 90 days a saved
      // link gets. Permanent codes (0 hours) are like saved links.
      end = guestlinks::expiresOf(link.c_str());
      if (!end && state.guestHours) end = now + state.guestHours * 3600;
    }
    it->second.expires = end ? end : now + (!it->second.account.empty() ? 60 * 24 : link.empty() ? 24 : 90 * 24) * 3600;
  } else if (it->second.expires && now && it->second.expires < now) {
    sessions.erase(it);
    return false;
  }
  // When it was last used, for the signed-in devices list (written to flash at most every 6 h).
  static uint32_t lastSeenSave = 0;
  if (now && now - it->second.seen > 600) {
    it->second.seen = now;
    if (!it->second.account.empty() && now - lastSeenSave > 6 * 3600) {
      lastSeenSave = now;
      saveSessions();
    }
  }
  out = it->second;
  // A screen acts as its profile's type (never more than its account).
  if (!out.account.empty() && !out.profiles.empty()) {
    auto p = profs.find(out.profiles[0]);
    if (p != profs.end()) out.role = shantyman::lowerRole(out.role, p->second.type);
  }
  return true;
}

bool profileLimited(const std::string& id, int* maxVol) {
  Lock l;
  auto p = profs.find(id);
  if (p == profs.end() || p->second.type != shantyman::Role::Limited) return false;
  if (maxVol) *maxVol = p->second.maxVol;
  return true;
}

bool setProfileType(const std::string& account, const std::string& id, shantyman::Role type, int maxVol, std::string& err) {
  Lock l;
  Account* a = find(account);
  if (!a || std::find(a->profiles.begin(), a->profiles.end(), id) == a->profiles.end()) return err = "No such profile.", false;
  if (type == shantyman::Role::Guest) return err = "Profiles are admin, member or limited ones.", false;
  if (shantyman::roleRank(type) > shantyman::roleRank(a->role)) return err = "A profile can't be more than its account.", false;
  profs[id].type = type == a->role ? shantyman::Role::Admin : type;  // the account's own: follows it
  profs[id].maxVol = constrain(maxVol, 5, 100);
  saveAccounts();
  return true;
}

void sessionsJson(const std::string& account, bool all, const std::string& currentToken, JsonArray out) {
  std::string cur = currentToken.empty() ? "" : sha256Hex(currentToken);
  Lock l;
  for (auto& kv : sessions) {
    if (kv.second.account.empty() || (!all && kv.second.account != account)) continue;
    JsonObject o = out.add<JsonObject>();
    o["id"] = kv.first.substr(0, 12);
    o["account"] = kv.second.account;
    o["agent"] = kv.second.agent;
    o["created"] = kv.second.created;
    o["seen"] = kv.second.seen;
    o["current"] = kv.first == cur;
  }
}

bool endSessionById(const std::string& id, const std::string& requester, bool admin, std::string& err) {
  if (id.size() != 12) return err = "Unknown device.", false;
  Lock l;
  for (auto it = sessions.begin(); it != sessions.end(); ++it)
    if (it->first.compare(0, 12, id) == 0) {
      if (!admin && it->second.account != requester) return err = "That isn't one of your devices.", false;
      sessions.erase(it);
      saveSessions();
      return true;
    }
  return err = "Unknown device (already signed out?).", false;
}

void endSession(const std::string& tok) {
  Lock l;
  sessions.erase(sha256Hex(tok));
  saveSessions();
}

void endSessionsOfExcept(const std::string& account, const std::string& keepToken) {
  std::string keep = keepToken.empty() ? "" : sha256Hex(keepToken);
  Lock l;
  for (auto it = sessions.begin(); it != sessions.end();)
    it = (it->second.account == account && it->first != keep) ? sessions.erase(it) : ++it;
  saveSessions();
}

void endSessionsOf(const std::string& account) {
  if (account.empty()) return endGuestSessions(false);
  Lock l;
  for (auto it = sessions.begin(); it != sessions.end();) it = it->second.account == account ? sessions.erase(it) : ++it;
  saveSessions();
}

void endGuestSessions(bool namedLinksToo) {
  Lock l;
  for (auto it = sessions.begin(); it != sessions.end();)
    it = (it->second.account.empty() && (namedLinksToo || it->second.link.empty())) ? sessions.erase(it) : ++it;
  saveSessions();
}

void endLinkSessions(const std::string& link) {
  if (link.empty()) return;
  Lock l;
  for (auto it = sessions.begin(); it != sessions.end();)
    it = (it->second.account.empty() && it->second.link == link) ? sessions.erase(it) : ++it;
  saveSessions();
}

// Checks a profile's PIN (true when it has none). Caller holds the lock.
static bool pinOkLocked(const std::string& id, const std::string& pin, std::string& err) {
  auto p = profs.find(id);
  if (p == profs.end() || p->second.pinHash.empty()) return true;
  PinTries& t = pinTries[id];
  if (t.until && (int32_t)(t.until - millis()) > 0) return err = "Too many wrong PINs for " + p->second.name + ". Try again in a few minutes.", false;
  if (pin.empty()) return err = "Enter the PIN for " + p->second.name + ".", false;
  if (hashPassword(pin, p->second.pinSalt) != p->second.pinHash) {
    if (++t.fails >= 5) t.fails = 0, t.until = millis() + 5UL * 60 * 1000;
    return err = "That PIN isn't right.", false;
  }
  t = PinTries();
  return true;
}

bool unlockProfile(const std::string& account, const std::string& id, const std::string& pin, std::string& err) {
  Lock l;
  Account* a = find(account);
  if (!a) return err = "No such account.", false;
  bool mine = false;
  for (auto& p : a->profiles) mine |= p == id;
  if (!mine) return err = "Pick one of your own profiles.", false;
  return pinOkLocked(id, pin, err);
}

bool setProfilePin(const std::string& account, const std::string& id, const std::string& pin, const std::string& current, bool admin,
                   std::string& err) {
  if (!pin.empty() && !shantyman::validPin(pin)) return err = "A PIN is 4 to 8 digits.", false;
  Lock l;
  Account* a = find(account);
  if (!a) return err = "No such account.", false;
  bool mine = false;
  for (auto& p : a->profiles) mine |= p == id;
  if (!mine) return err = "Pick one of your own profiles.", false;
  if (!admin && !pinOkLocked(id, current, err)) return false;  // changing a PIN takes the old one (admins can reset)
  Profile& p = profs[id];
  if (pin.empty()) p.pinSalt = p.pinHash = "";
  else p.pinSalt = randomHex(16), p.pinHash = hashPassword(pin, p.pinSalt);
  pinTries.erase(id);
  saveAccounts();
  return true;
}

bool setActiveProfiles(const std::string& tok, const std::vector<std::string>& ids, const std::map<std::string, std::string>& pins,
                       std::string& err) {
  Lock l;
  auto it = sessions.find(sha256Hex(tok));
  if (it == sessions.end()) return err = "Not signed in.", false;
  Account* a = find(it->second.account);
  if (!a) return err = "Guests don't have profiles.", false;
  std::vector<std::string> ok;
  for (auto& id : ids)
    for (auto& mine : a->profiles)
      if (mine == id) {
        // A PIN-protected profile needs its PIN to be picked, unless this screen already has it.
        bool already = std::find(it->second.profiles.begin(), it->second.profiles.end(), id) != it->second.profiles.end();
        auto pin = pins.find(id);
        if (!already && !pinOkLocked(id, pin == pins.end() ? "" : pin->second, err)) return false;
        ok.push_back(id);
      }
  if (ok.empty()) return err = "Pick one of your profiles.", false;
  ok.resize(1);  // one profile per screen (sharing moods and looks covers listening together)
  it->second.profiles = ok;
  saveSessions();
  return true;
}

void profilesJson(const std::string& account, JsonArray out) {
  Lock l;
  Account* a = find(account);
  if (!a) return;
  for (auto& id : a->profiles) {
    JsonObject o = out.add<JsonObject>();
    o["id"] = id;
    o["name"] = profs[id].name;
    o["color"] = profs[id].color;
    o["pin"] = !profs[id].pinHash.empty();
    o["type"] = shantyman::roleName(shantyman::lowerRole(a->role, profs[id].type));
    o["maxVol"] = profs[id].maxVol;
  }
}

// Profile names are unique within an account (ignoring case); other accounts can reuse them ("Kids" on each).
static bool nameTakenLocked(Account* a, const std::string& name, const std::string& except) {
  auto low = [](std::string x) { for (auto& c : x) c = tolower((unsigned char)c); return x; };
  for (auto& p : a->profiles)
    if (p != except && low(profs[p].name) == low(name)) return true;
  return false;
}

bool addProfile(const std::string& account, const std::string& name, std::string& id, std::string& err) {
  if (!shantyman::validName(name)) return err = "Names are 1–32 characters, no quotes.", false;
  Lock l;
  Account* a = find(account);
  if (!a) return err = "No such account.", false;
  if ((int)a->profiles.size() >= MAX_PROFILES) return err = "That's the most profiles one account can have.", false;
  if (nameTakenLocked(a, name, "")) return err = "You already have a profile with that name.", false;
  id = newProfileLocked(name);
  a->profiles.push_back(id);
  saveAccounts();
  return true;
}

static bool owns(Account* a, const std::string& id) {
  for (auto& p : a->profiles)
    if (p == id) return true;
  return false;
}

bool renameProfile(const std::string& account, const std::string& id, const std::string& name, const std::string& color,
                   std::string& err) {
  if (!shantyman::validName(name)) return err = "Names are 1–32 characters, no quotes.", false;
  Lock l;
  Account* a = find(account);
  if (!a || !owns(a, id)) return err = "Not one of your profiles.", false;
  if (nameTakenLocked(a, name, id)) return err = "You already have a profile with that name.", false;
  profs[id].name = name;
  if (shantyman::validHexColor(color)) profs[id].color = color;
  saveAccounts();
  return true;
}

bool removeProfile(const std::string& account, const std::string& id, std::string& err) {
  Lock l;
  Account* a = find(account);
  if (!a || !owns(a, id)) return err = "Not one of your profiles.", false;
  if (a->profiles.size() == 1) return err = "An account keeps at least one profile.", false;
  for (size_t i = 0; i < a->profiles.size(); i++)
    if (a->profiles[i] == id) a->profiles.erase(a->profiles.begin() + i);
  profs.erase(id);
  LittleFS.remove(("/profiles/" + id + ".json").c_str());
  for (auto& kv : sessions) {
    auto& p = kv.second.profiles;
    for (size_t i = 0; i < p.size(); i++)
      if (p[i] == id) p.erase(p.begin() + i--);
    if (p.empty() && kv.second.account == account) p.push_back(a->profiles[0]);
  }
  saveAccounts();
  saveSessions();
  return true;
}

// Profile files: {"prefs":{…},"fav":{"AM":[…],"FM":[…],"SW":[…]}}
static bool readProfile(const std::string& id, JsonDocument& d) {
  File f = LittleFS.open(("/profiles/" + id + ".json").c_str(), "r");
  if (!f) return false;
  bool ok = !deserializeJson(d, f);
  f.close();
  return ok;
}
static void writeProfile(const std::string& id, JsonDocument& d) {
  File f = LittleFS.open(("/profiles/" + id + ".json").c_str(), "w");
  if (!f) return;
  serializeJson(d, f);
  f.close();
}

String prefs(const std::string& id) {
  Lock l;
  JsonDocument d;
  if (!readProfile(id, d) || !d["prefs"].is<JsonObject>()) return "{}";
  String out;
  serializeJson(d["prefs"], out);
  return out;
}

bool setPrefs(const std::string& id, const String& json) {
  if (json.length() > 8192) return false;
  JsonDocument p;
  if (deserializeJson(p, json) || !p.is<JsonObject>()) return false;
  Lock l;
  if (!profs.count(id)) return false;
  JsonDocument d;
  readProfile(id, d);
  d["prefs"] = p.as<JsonObject>();
  writeProfile(id, d);
  return true;
}

static std::vector<uint32_t> favLocked(const std::string& id, const char* band) {
  std::vector<uint32_t> v;
  JsonDocument d;
  if (readProfile(id, d))
    for (JsonVariant k : d["fav"][band].as<JsonArray>()) v.push_back(k | 0u);
  return v;
}

std::vector<uint32_t> favorites(const std::string& id, const char* band) {
  Lock l;
  return favLocked(id, band);
}

bool toggleFavorite(const std::string& id, const char* band, uint32_t khz) {
  Lock l;
  if (!profs.count(id)) return false;
  JsonDocument d;
  readProfile(id, d);
  std::vector<uint32_t> v;
  for (JsonVariant k : d["fav"][band].as<JsonArray>()) v.push_back(k | 0u);
  bool now = shantyman::toggleFavorite(v, khz);
  JsonArray a = d["fav"][band].to<JsonArray>();
  for (uint32_t k : v) a.add(k);
  writeProfile(id, d);
  return now;
}

static void nameOwnersLocked(JsonVariant list) {
  if (!list.is<JsonArray>()) return;
  for (JsonObject x : list.as<JsonArray>()) {
    const char* o = x["owner"] | "";
    if (!*o) continue;
    auto it = profs.find(o);
    x["ownerName"] = it != profs.end() ? it->second.name.c_str() : "a removed profile";
    for (auto& a : accts)  // and its account, since two accounts can each have a "Kids"
      if (std::find(a.profiles.begin(), a.profiles.end(), o) != a.profiles.end()) { x["ownerAccount"] = a.name.c_str(); break; }
  }
}
void nameOwners(JsonVariant list) {
  Lock l;
  nameOwnersLocked(list);
}

String personalJson(const Session& s) {
  JsonDocument d;
  if (s.account.empty()) {
    d["guest"] = true;
  } else {
    d["account"] = s.account;
    d["role"] = shantyman::roleName(s.role);  // this screen's: its profile's type
    {
      Lock l;
      Account* acc = find(s.account);
      d["accountRole"] = shantyman::roleName(acc ? acc->role : s.role);  // what its profiles can be at most
    }
    profilesJson(s.account, d["profiles"].to<JsonArray>());
    JsonArray act = d["active"].to<JsonArray>();
    for (auto& id : s.profiles) act.add(id);
    Lock l;
    for (const char* band : {"AM", "FM", "SW"}) {
      std::vector<std::vector<uint32_t>> lists;
      for (auto& id : s.profiles) lists.push_back(favLocked(id, band));
      JsonArray a = d["fav"][band].to<JsonArray>();
      for (uint32_t k : shantyman::mergeFavorites(lists)) a.add(k);
    }
    // This screen's profile's own versions of the radio's moods, looks and sound, and its defaults.
    if (!s.profiles.empty()) {
      JsonDocument ov;
      ovr::get(s.profiles[0].c_str(), ov);
      d["ovr"] = ov;
    }
    // This screen's profiles' own scenes and moods (shared ones are in everyone's state).
    scenes::mineJson(s.profiles, d["scenes"].to<JsonArray>());
    moods::mineJson(s.profiles, d["moods"].to<JsonArray>());
    nameOwnersLocked(d["scenes"]);
    nameOwnersLocked(d["moods"]);
  }
  String out;
  serializeJson(d, out);
  return out;
}

bool recoverAdmin(const std::string& name, const std::string& pw, std::string& err) {
  if (!shantyman::validName(name)) return err = "Names are 1–32 characters, no quotes.", false;
  if (!shantyman::validPassword(pw)) return err = "Passwords need at least 6 characters.", false;
  std::string salt = randomHex(16), h = hashPassword(pw, salt);
  Lock l;
  Account* a = find(name);
  if (!a) {
    Account n;
    n.name = name;
    n.profiles.push_back(newProfileLocked(name));
    accts.push_back(n);
    a = &accts.back();
  }
  a->role = shantyman::Role::Admin;
  a->salt = salt;
  a->hash = h;
  for (auto it = sessions.begin(); it != sessions.end();) it = it->second.account == name ? sessions.erase(it) : ++it;
  saveAccounts();
  saveSessions();
  return true;
}

void exportJson(JsonObject out) {
  Lock l;
  File f = LittleFS.open("/accounts.json", "r");
  if (f) {
    JsonDocument d;
    if (!deserializeJson(d, f)) out["accounts"] = d.as<JsonObject>();
    f.close();
  }
  ovr::exportJson(out["overrides"].to<JsonObject>());
  JsonObject data = out["profileData"].to<JsonObject>();
  for (auto& kv : profs) {
    File p = LittleFS.open(("/profiles/" + kv.first + ".json").c_str(), "r");
    if (!p) continue;
    JsonDocument d;
    if (!deserializeJson(d, p)) data[kv.first] = d.as<JsonVariant>();
    p.close();
  }
}

bool importJson(JsonVariantConst in) {
  if (!in["accounts"]["accounts"].is<JsonArrayConst>() || in["accounts"]["accounts"].size() == 0) return false;
  {
    Lock l;
    File f = LittleFS.open("/accounts.json", "w");
    if (!f) return false;
    serializeJson(in["accounts"], f);
    f.close();
    LittleFS.mkdir("/profiles");
    for (JsonPairConst kv : in["profileData"].as<JsonObjectConst>()) {
      std::string id = kv.key().c_str();
      if (!shantyman::validProfileId(id)) continue;
      File p = LittleFS.open(("/profiles/" + id + ".json").c_str(), "w");
      if (!p) continue;
      serializeJson(kv.value(), p);
      p.close();
    }
    ovr::importJson(in["overrides"].as<JsonObjectConst>());
    LittleFS.remove("/sessions.json");  // everyone signs in again
  }
  load();
  return true;
}

}  // namespace accounts
