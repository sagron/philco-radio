#pragma once
// Everything the radio saves, and what happens to each piece. See docs/SETTINGS.md.
//
//   Backup  in the backup file (Setup > Backup), and kept across every update;
//   Carry   kept across every update, but never in the backup file (why says: sign-ins, the Wi-Fi
//           password, caches the radio fills again, your own recordings);
//   Drop    safe to lose (why says: a timer, a status line, something the radio works out again).
//
// Saved settings (NVS) are never touched by an update. Files on the web-files partition are kept
// across an update of the web files only if they're Backup or Carry here (src/fw_update.cpp), and
// put back from the radio's own copy if the web files were replaced over USB (src/settings.cpp).
// The backup file holds every Backup setting and file as it is, so restoring one is the same as
// updating from the version that made it.
//
// tools/check_settings.py (run by the build workflow) fails if the firmware saves a setting or writes
// a file that isn't listed here. A key can be exact or a pattern as the code makes it ("khz%d",
// "%sOn": %d is digits, %s is letters and digits). Keep a key listed for as long as any code reads
// it, so a backup from an older version still carries what that version's loaders convert.
#include <cstdint>

namespace settings {

enum class Keep : uint8_t { Backup, Carry, Drop };

struct Key {
  const char* ns;
  const char* key;  // "*": every key in the namespace
  Keep keep;
  const char* why;
};
struct Path {
  const char* path;  // ends in '/': every file in that folder (one level)
  Keep keep;
  const char* why;
};

inline constexpr Key KEYS[] = {
    // The radio's own settings (src/app_state.cpp). What was playing comes back with a backup too.
    {"shantyman", "power", Keep::Backup, ""},
    {"shantyman", "source", Keep::Backup, ""},
    {"shantyman", "band", Keep::Backup, ""},
    {"shantyman", "khz%d", Keep::Backup, ""},
    {"shantyman", "fav%d", Keep::Backup, ""},
    {"shantyman", "netIdx", Keep::Backup, ""},
    {"shantyman", "vol", Keep::Backup, ""},
    {"shantyman", "treble", Keep::Backup, ""},
    {"shantyman", "bass", Keep::Backup, ""},
    {"shantyman", "sub", Keep::Backup, ""},
    {"shantyman", "profile", Keep::Backup, ""},
    {"shantyman", "bright", Keep::Backup, ""},
    {"shantyman", "drwLight", Keep::Backup, ""},
    {"shantyman", "drwBright", Keep::Backup, ""},
    {"shantyman", "tunerBands", Keep::Backup, ""},
    {"shantyman", "ledSw", Keep::Backup, ""},
    {"shantyman", "ledAm", Keep::Backup, ""},
    {"shantyman", "ledDrw", Keep::Backup, ""},
    {"shantyman", "ledRev", Keep::Backup, ""},
    // Light zones: the prefix is back, flr, or z2, z3...
    {"shantyman", "%sUse", Keep::Backup, ""},
    {"shantyman", "%sNm", Keep::Backup, ""},
    {"shantyman", "%sN", Keep::Backup, ""},
    {"shantyman", "%sRev", Keep::Backup, ""},
    {"shantyman", "%sOut", Keep::Backup, ""},
    {"shantyman", "%sPin", Keep::Backup, ""},
    {"shantyman", "%sDPin", Keep::Backup, ""},
    {"shantyman", "%sRgb", Keep::Backup, ""},
    {"shantyman", "%sOn", Keep::Backup, ""},
    {"shantyman", "%sAlw", Keep::Backup, ""},
    {"shantyman", "%sBr", Keep::Backup, ""},
    {"shantyman", "%sCol", Keep::Backup, ""},
    {"shantyman", "%sFx", Keep::Backup, ""},
    {"shantyman", "%sAmt", Keep::Backup, ""},
    {"shantyman", "%sSpd", Keep::Backup, ""},
    // The first builds' fixed glows: read once to set up the light zones.
    {"shantyman", "ledFloor", Keep::Backup, ""},
    {"shantyman", "ledBackL", Keep::Backup, ""},
    {"shantyman", "ledBack", Keep::Backup, ""},
    {"shantyman", "ledBackR", Keep::Backup, ""},
    {"shantyman", "lkFor", Keep::Backup, ""},
    {"shantyman", "lkOther", Keep::Backup, ""},
    {"shantyman", "ledColor", Keep::Backup, ""},
    {"shantyman", "ledFx", Keep::Backup, ""},
    {"shantyman", "ledFxAmt", Keep::Backup, ""},
    {"shantyman", "ledFxSpd", Keep::Backup, ""},
    {"shantyman", "bal", Keep::Backup, ""},
    {"shantyman", "chMode", Keep::Backup, ""},
    {"shantyman", "subX", Keep::Backup, ""},
    {"shantyman", "subPh", Keep::Backup, ""},
    {"shantyman", "subDly", Keep::Backup, ""},
    {"shantyman", "bassMain", Keep::Backup, ""},
    {"shantyman", "roomOut", Keep::Backup, ""},
    {"shantyman", "fixVol", Keep::Backup, ""},
    {"shantyman", "tvIn", Keep::Backup, ""},
    {"shantyman", "hasPhono", Keep::Backup, ""},
    {"shantyman", "hasSub", Keep::Backup, ""},
    {"shantyman", "castWake", Keep::Backup, ""},
    {"shantyman", "castOff", Keep::Backup, ""},
    {"shantyman", "profDef", Keep::Backup, ""},
    {"shantyman", "wiimName", Keep::Backup, ""},
    {"shantyman", "volStep", Keep::Backup, ""},
    {"shantyman", "gOn", Keep::Backup, ""},
    {"shantyman", "gOpen", Keep::Backup, ""},
    {"shantyman", "gMaxV", Keep::Backup, ""},
    {"shantyman", "gHrs", Keep::Backup, ""},
    {"shantyman", "gKey", Keep::Drop, "the old shared guest code: removed at start, so cards printed with it stop working"},
    {"shantyman", "gRotD", Keep::Drop, "the old shared guest code's rotation: removed at start"},
    {"shantyman", "gDay", Keep::Drop, "the old shared guest code's day: removed at start"},
    {"shantyman", "annc", Keep::Backup, ""},
    {"shantyman", "anncPwr", Keep::Backup, ""},
    {"shantyman", "anncEv", Keep::Backup, ""},
    {"shantyman", "anncVol", Keep::Backup, ""},
    {"shantyman", "anncV", Keep::Backup, ""},
    {"shantyman", "zip", Keep::Backup, ""},
    {"shantyman", "tz", Keep::Backup, ""},
    {"shantyman", "tzName", Keep::Backup, ""},
    {"shantyman", "alOn", Keep::Backup, ""},
    {"shantyman", "alMin", Keep::Backup, ""},
    {"shantyman", "alDays", Keep::Backup, ""},
    {"shantyman", "alBand", Keep::Backup, ""},
    {"shantyman", "alKhz", Keep::Backup, ""},
    {"shantyman", "alVol", Keep::Backup, ""},
    {"shantyman", "alRamp", Keep::Backup, ""},
    {"philco", "*", Keep::Drop, "settings from before the rename: copied into \"shantyman\" at start, then erased"},
    // This file's own bookkeeping (src/settings.cpp).
    {"settings", "ver", Keep::Drop, "the settings version that last ran here; a restore sets it from the backup"},
    {"settings", "fw", Keep::Drop, "the firmware that last ran here"},
    {"settings", "id", Keep::Drop, "pairs these settings with the files on the web-files partition (a new one at a fresh start)"},
    {"settings", "notice", Keep::Drop, "a message for the app after files were put back from the radio's own copy"},
    // Alexa and Google through AWS, and the radio's name (src/cloud.cpp): its identity carries on.
    {"cloud", "on", Keep::Backup, ""},
    {"cloud", "name", Keep::Backup, ""},
    {"cloud", "room", Keep::Backup, ""},
    {"cloud", "service", Keep::Backup, ""},
    {"cloud", "endpoint", Keep::Backup, ""},
    {"cloud", "thing", Keep::Backup, ""},
    {"cloud", "cert", Keep::Backup, ""},
    {"cloud", "key", Keep::Backup, ""},
    {"cloud", "radio", Keep::Backup, ""},
    {"cloud", "secret", Keep::Backup, ""},
    {"cloud", "findId", Keep::Backup, ""},
    {"downloads", "lib", Keep::Backup, ""},
    {"fw", "auto", Keep::Backup, ""},
    {"fw", "bad", Keep::Drop, "the release that failed to install, so it isn't tried again by itself"},
    {"ha", "on", Keep::Backup, ""},
    {"ha", "tls", Keep::Backup, ""},
    {"ha", "host", Keep::Backup, ""},
    {"ha", "port", Keep::Backup, ""},
    {"ha", "user", Keep::Backup, ""},
    {"ha", "pass", Keep::Backup, ""},
    {"ha", "prefix", Keep::Backup, ""},
    {"halinks", "url", Keep::Backup, ""},
    {"halinks", "token", Keep::Carry, "a Home Assistant access token is a password: never in the backup file"},
    {"lib", "servers", Keep::Backup, ""},
    {"scenes", "cur", Keep::Drop, "the light scene running now"},
    {"scenes", "bv", Keep::Backup, "which built-in scenes were added: an older backup gets the newer ones"},
    {"scenes", "def", Keep::Backup, ""},
    {"moods", "bv", Keep::Backup, "which built-in moods were added: an older backup gets the newer ones"},
    {"local", "auto", Keep::Backup, ""},
    {"local", "mode", Keep::Backup, ""},
    {"local", "src", Keep::Backup, ""},
    {"local", "zip", Keep::Backup, ""},
    {"local", "cc", Keep::Backup, ""},
    {"local", "rng", Keep::Backup, ""},
    {"local", "hOn", Keep::Backup, ""},
    {"local", "hLat", Keep::Backup, ""},
    {"local", "hLon", Keep::Backup, ""},
    {"local", "hLbl", Keep::Backup, ""},
    {"local", "hCc", Keep::Backup, ""},
    {"local", "place", Keep::Backup, ""},
    {"local", "lat", Keep::Backup, ""},
    {"local", "lon", Keep::Backup, ""},
    {"local", "ipChk", Keep::Drop, "when the location was last estimated from the internet connection"},
    {"local", "lsrc", Keep::Drop, "which list the local stations came from: worked out again"},
    {"local", "upd", Keep::Drop, "when the local stations were last looked up"},
    {"local", "msg", Keep::Drop, "a status line"},
    {"wiimout", "spk", Keep::Backup, ""},
    {"net", "ssid", Keep::Carry, "set on the setup page; another home's Wi-Fi from a backup would cut the radio off"},
    {"net", "pass", Keep::Carry, "the Wi-Fi password, with the network name"},
    {"net", "ui", Keep::Carry, "the password between the radio's front end and its own API: set up once"},
    {"net", "wiim", Keep::Backup, ""},
    {"net", "wiimId", Keep::Backup, ""},
    {"net", "subnets", Keep::Backup, ""},
    {"net", "host", Keep::Backup, ""},
    {"net", "findMe", Keep::Backup, ""},
    {"net", "fresh", Keep::Drop, "\"find my radio\" for an hour after the setup page"},
    {"net", "ip", Keep::Drop, "the address the radio last had"},
    {"net", "ipOld", Keep::Drop, "the address before a change, until the admin dismisses the notice"},
    {"rb", "*", Keep::Drop, "update safety: counts the starts of a new version and remembers one that failed"},
    {"sked", "auto", Keep::Backup, ""},
    {"sked", "last", Keep::Drop, "when the shortwave schedule was last checked"},
    {"sked", "lm", Keep::Drop, "the schedule file's date, to download it only when it changes"},
    {"sked", "season", Keep::Drop, "which schedule season is loaded"},
    {"sked", "msg", Keep::Drop, "a status line"},
    {"streams", "auto", Keep::Backup, ""},
    {"streams", "last", Keep::Drop, "when the streams were last checked"},
    {"alarm", "fired", Keep::Drop, "the day the alarm last went off, so a restart within the minute doesn't repeat it"},
    {"acme", "on", Keep::Backup, ""},
    {"acme", "staging", Keep::Backup, ""},
    {"acme", "domain", Keep::Backup, ""},
    {"acme", "email", Keep::Backup, ""},
    {"acme", "prov", Keep::Backup, ""},
    {"acme", "cfTok", Keep::Backup, ""},
    {"acme", "write", Keep::Backup, ""},
    {"acme", "adSrv", Keep::Backup, ""},
    {"acme", "adUser", Keep::Backup, ""},
    {"acme", "adKey", Keep::Backup, ""},
    {"acme", "adSub", Keep::Backup, ""},
    {"acme", "adFull", Keep::Backup, ""},
    {"acme", "issued", Keep::Backup, ""},
    {"acme", "lastOk", Keep::Drop, "when the certificate was last renewed"},
    {"secure", "updtok", Keep::Carry, "the laptop-upload token (its hash): make a new one for another radio"},
    {"secure", "tlstok", Keep::Carry, "the certificate-upload token (its hash): make a new one for another radio"},
};

inline constexpr Path FILES[] = {
    {"/stations.json", Keep::Backup, "your stations (the web files bring a starting list; yours wins)"},
    {"/calibration.json", Keep::Backup, ""},
    {"/profiles.json", Keep::Backup, ""},
    {"/controls.json", Keep::Backup, ""},
    {"/accounts.json", Keep::Backup, ""},
    {"/profiles/", Keep::Backup, "each person's own settings"},
    {"/ovr/", Keep::Backup, "each person's changes to the radio's settings"},
    {"/lightscenes.json", Keep::Backup, ""},
    {"/moods.json", Keep::Backup, ""},
    {"/wxalerts.json", Keep::Backup, ""},
    {"/guestlinks.json", Keep::Backup, ""},
    {"/vis-custom.js", Keep::Backup, "your own display effects"},
    {"/tls/", Keep::Backup, "the radio's certificate and key, and the Let's Encrypt account key"},
    {"/guestcodes.json", Keep::Carry, "guests' sign-in codes: they run out within hours, so never in a backup"},
    {"/sessions.json", Keep::Carry, "who's signed in: kept so an update doesn't sign everyone out, never in a backup"},
    {"/announce/custom/", Keep::Carry, "your recordings: audio is too big for the backup file (keep your originals)"},
    {"/health.json", Keep::Carry, "stream check results: the next check fills it again"},
    {"/local.json", Keep::Carry, "the local stations found: looked up again"},
    {"/settings-id", Keep::Carry, "marks the files as this radio's (src/settings.cpp)"},
    {"/lc/", Keep::Drop, "local stations cached for other places: looked up again"},
};

}  // namespace settings
