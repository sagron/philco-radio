#include "link_proto.h"

#include "hub_logic.h"

#include <stdio.h>
#include <string.h>

namespace shantyman {

uint8_t crc8(const char* data, size_t len) {
  uint8_t c = 0;
  for (size_t i = 0; i < len; i++) {
    c ^= (uint8_t)data[i];
    for (int b = 0; b < 8; b++) c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
  }
  return c;
}

std::string linkEncode(const std::string& json) {
  char tail[5];
  snprintf(tail, sizeof tail, "*%02x", crc8(json.data(), json.size()));
  return json + tail + "\n";
}

bool linkDecode(const std::string& line, std::string& json) {
  size_t n = line.size();
  while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) n--;
  if (n < 4 || line[n - 3] != '*') return false;
  unsigned v = 0;
  if (sscanf(line.c_str() + n - 2, "%2x", &v) != 1) return false;
  if (crc8(line.data(), n - 3) != (uint8_t)v) return false;
  json.assign(line, 0, n - 3);
  return true;
}

const char* roleName(Role r) {
  switch (r) {
    case Role::Guest: return "guest";
    case Role::Member: return "member";
    case Role::Admin: return "admin";
    case Role::Limited: return "limited";
  }
  return "guest";
}

bool roleFromName(const char* s, Role& out) {
  if (!s) return false;
  if (!strcmp(s, "guest")) out = Role::Guest;
  else if (!strcmp(s, "member")) out = Role::Member;
  else if (!strcmp(s, "admin")) out = Role::Admin;
  else if (!strcmp(s, "limited")) out = Role::Limited;
  else return false;
  return true;
}

int roleRank(Role r) { return r == Role::Admin ? 3 : r == Role::Member ? 2 : r == Role::Limited ? 1 : 0; }
Role lowerRole(Role a, Role b) { return roleRank(a) <= roleRank(b) ? a : b; }

static bool inList(const char* c, const char* const* list) {
  for (; *list; list++)
    if (!strcmp(c, *list)) return true;
  return false;
}

bool commandAllowed(Role r, const char* cmd) {
  if (!cmd || !*cmd) return false;
  // Guests and limited profiles: play anything (any source, station or track), turn it up or down
  // (within their limit) and pick the radio's or shared moods, looks and sound profiles whole. No
  // fine-tuning (tone, colours, effects, brightness), no place change, nothing saved. Limited
  // profiles also keep their own favourites (secure.cpp handles those before this).
  // Limited profiles also keep their own choices: their defaults, their own (private) moods and their
  // versions of the radio's (built from looks and sound profiles, the volume within their limit).
  static const char* const limitedOwn[] = {"lightSceneDefault", "profileDefault", "moodSave", "moodDelete", "ovrReset", nullptr};
  static const char* const playOk[] = {"power", "volume", "mute", "source", "tune", "step", "next", "track", "playPause",
                                       "playInternet", "seek", "musicWanted", "profile", "sleep", "lightScene", "mood", "endMood",
                                       "weatherRadio", "wxSilence", "outageLight", nullptr};  // anyone can silence a weather alert, or light the room in a power cut
  static const char* const adminOnly[] = {"wifiReset", "wifiScan", "wifiJoin", "findMe", "wifi6", "apPref", "setWiim", "ampFind", "setHostName", "setSubnets", "guest",
                                          "guestNewKey", "fwCheck", "fwInstall", "fwAuto", "fwChannel", "controlsReset", "knobZero", "test", "irLearn",
                                          "setTz", "setZip", "setLocation", "locationAuto", "moodsReset", "lightScenesReset", "wxConfig", "wxTest", "mainsConfig",
                                          "haConfig", "haLinks", "haDevices", "haTest", "alertDismiss", "castConfig", "wiimName",
                                          // what's wired in: light pins, turntable, sub, TV input
                                          "ledLayout", "hasPhono", "hasSub", "tvInput",
                                          // downloads (extra voices) and the SD card
                                          "dlRefresh", "dlInstall", "dlRemove", "dlCancel", "dlLibrary", "sdCheck", "sdEject", "sdFormat",
                                          nullptr};  // Home Assistant and notifications are admin pages
  switch (r) {
    case Role::Admin: return true;
    case Role::Member: return !inList(cmd, adminOnly);
    case Role::Guest: return inList(cmd, playOk);
    case Role::Limited: return inList(cmd, playOk) || inList(cmd, limitedOwn);
  }
  return false;
}

static bool startsWith(const char* s, const char* p) { return strncmp(s, p, strlen(p)) == 0; }

bool requestAllowed(Role r, const char* method, const char* path) {
  if (!method || !path || !startsWith(path, "/api/")) return false;
  // The radio's own server decodes %XX and would match "/api/%62ackup" to /api/backup: only
  // plain paths get past here, so the checks below see what will actually run.
  if (!plainPath(path)) return false;
  if (r == Role::Admin) return true;
  bool get = !strcmp(method, "GET");
  if (r == Role::Guest || r == Role::Limited)  // limited profiles look things up like guests (the library, artwork)
    return get && !startsWith(path, "/api/lib/addserver") && !startsWith(path, "/api/lib/rmserver") &&
           (startsWith(path, "/api/lib/") || !strcmp(path, "/api/lib") || startsWith(path, "/api/guest/stations") ||
            !strcmp(path, "/api/art"));  // the playing track's artwork
  // Members: everything but backups/restore, restart, Wi-Fi setup and adding library servers.
  static const char* const adminPaths[] = {"/api/backup", "/api/restore", "/api/restart", "/api/setup",
                                           "/api/scan", "/api/lib/addserver", "/api/lib/rmserver", "/api/cloud",
                                           "/api/guestlinks", "/api/viscustom", "/api/controls", nullptr};  // custom effects run on every display; controls: the panel's wiring
  for (const char* const* p = adminPaths; *p; p++)
    if (startsWith(path, *p)) return false;
  return true;
}

bool commandNeedsConfirm(const char* cmd) {
  // Forget the Wi-Fi (the radio drops off the network), install firmware, send everything to a
  // Home Assistant server, erase the SD card.
  static const char* const risky[] = {"wifiReset", "wifiJoin", "fwInstall", "haConfig", "haLinks", "sdFormat", nullptr};
  return cmd && inList(cmd, risky);
}

bool requestNeedsConfirm(const char* method, const char* path) {
  if (!method || !path) return false;
  // Looking is fine, except the backup: it holds every secret (the certificate's and voice service's
  // keys, account password hashes), so a screen left signed in can't just download it.
  if (!strcmp(method, "GET")) return startsWith(path, "/api/backup");
  // Restore a backup (replaces everything), Wi-Fi setup, voice control (set up / forget / links),
  // your own visualizer code (runs on every display), guest links (let people in), accounts
  // (create, remove, roles, someone else's password), firmware uploads and the certificate.
  static const char* const risky[] = {"/api/restore", "/api/setup", "/api/cloud", "/api/viscustom", "/api/guestlinks",
                                      "/api/update", "/api/tls", nullptr};
  for (const char* const* p = risky; *p; p++)
    if (startsWith(path, *p)) return true;
  return false;
}

}  // namespace shantyman
