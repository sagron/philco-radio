#include <nvs.h>
#include "logbuf.h"
#include <nvs_flash.h>
#include <vector>
#include <cstring>
#include "app_state.h"
#include "announce.h"

#include "light_fx.h"
#include "settings.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <esp_random.h>

#include <algorithm>

using shantyman::Band;
using shantyman::BAND_COUNT;

AppState state;
std::vector<SoundProfile> profiles;

static Preferences prefs;
static bool persistPending = false;
static uint32_t lastTouch = 0;
static volatile bool broadcastPending = true;

static const char* SOURCE_NAMES[] = {"RADIO", "PHONO", "BT", "USB", "NET", "INTERNET", "TV"};

const char* sourceName(Source s) { return SOURCE_NAMES[static_cast<int>(s)]; }

bool sourceFromName(const char* n, Source& out) {
  for (int i = 0; i < (int)(sizeof(SOURCE_NAMES) / sizeof(SOURCE_NAMES[0])); i++)
    if (strcmp(n, SOURCE_NAMES[i]) == 0) {
      out = static_cast<Source>(i);
      return true;
    }
  return false;
}

void touchState(bool persist) {
  broadcastPending = true;
  if (persist) {
    persistPending = true;
    lastTouch = millis();
  }
}

bool stateDirtyForBroadcast() {
  bool d = broadcastPending;
  broadcastPending = false;
  return d;
}

// Settings saved before the rename to Shantyman live under "philco": copied once to "shantyman"
// (every key and type as it is), then the old namespace is erased.
static void migrateOldSettings() {
  nvs_iterator_t it = nullptr;
  if (nvs_entry_find(NVS_DEFAULT_PART_NAME, "philco", NVS_TYPE_ANY, &it) != ESP_OK) return;  // nothing old
  nvs_handle_t from, to;
  if (nvs_open("philco", NVS_READWRITE, &from) != ESP_OK) { nvs_release_iterator(it); return; }
  if (nvs_open("shantyman", NVS_READWRITE, &to) != ESP_OK) { nvs_close(from); nvs_release_iterator(it); return; }
  int n = 0;
  do {
    nvs_entry_info_t e;
    nvs_entry_info(it, &e);
    // settings: every key of the old "philco" namespace, copied into "shantyman" as it is
    switch (e.type) {
      case NVS_TYPE_U8: { uint8_t v; if (nvs_get_u8(from, e.key, &v) == ESP_OK) nvs_set_u8(to, e.key, v); } break;
      case NVS_TYPE_I8: { int8_t v; if (nvs_get_i8(from, e.key, &v) == ESP_OK) nvs_set_i8(to, e.key, v); } break;
      case NVS_TYPE_U16: { uint16_t v; if (nvs_get_u16(from, e.key, &v) == ESP_OK) nvs_set_u16(to, e.key, v); } break;
      case NVS_TYPE_I16: { int16_t v; if (nvs_get_i16(from, e.key, &v) == ESP_OK) nvs_set_i16(to, e.key, v); } break;
      case NVS_TYPE_U32: { uint32_t v; if (nvs_get_u32(from, e.key, &v) == ESP_OK) nvs_set_u32(to, e.key, v); } break;
      case NVS_TYPE_I32: { int32_t v; if (nvs_get_i32(from, e.key, &v) == ESP_OK) nvs_set_i32(to, e.key, v); } break;
      case NVS_TYPE_U64: { uint64_t v; if (nvs_get_u64(from, e.key, &v) == ESP_OK) nvs_set_u64(to, e.key, v); } break;
      case NVS_TYPE_I64: { int64_t v; if (nvs_get_i64(from, e.key, &v) == ESP_OK) nvs_set_i64(to, e.key, v); } break;
      case NVS_TYPE_STR: {
        size_t len = 0;
        if (nvs_get_str(from, e.key, nullptr, &len) == ESP_OK) {
          std::vector<char> b(len);
          if (nvs_get_str(from, e.key, b.data(), &len) == ESP_OK) nvs_set_str(to, e.key, b.data());
        }
      } break;
      case NVS_TYPE_BLOB: {
        size_t len = 0;
        if (nvs_get_blob(from, e.key, nullptr, &len) == ESP_OK) {
          std::vector<uint8_t> b(len);
          if (nvs_get_blob(from, e.key, b.data(), &len) == ESP_OK) nvs_set_blob(to, e.key, b.data(), len);
        }
      } break;
      default: break;
    }
    n++;
  } while (nvs_entry_next(&it) == ESP_OK);
  nvs_release_iterator(it);
  if (nvs_commit(to) == ESP_OK) {
    nvs_erase_all(from);
    nvs_commit(from);
  }
  nvs_close(to);
  nvs_close(from);
  log_event("Moved %d saved settings to the new name", n);
}

static LightLook captureLook() {
  LightLook l;
  memset(&l, 0, sizeof l);
  l.version = 1;
  l.brightness = state.brightness;
  l.drawerBright = state.drawerBright;
  l.drawerLight = state.drawerLight;
  memcpy(l.color, state.ledColor, sizeof l.color);
  memcpy(l.fx, state.ledFx, sizeof l.fx);
  memcpy(l.amt, state.ledFxAmt, sizeof l.amt);
  memcpy(l.spd, state.ledFxSpeed, sizeof l.spd);
  for (int a = 0; a < AMB_COUNT; a++) {
    const AmbientLight& L = state.amb[a];
    l.amb[a] = {L.on, L.bright, L.color, L.fx, L.amt, L.spd};
  }
  return l;
}
static void applyLook(const LightLook& l) {
  state.brightness = l.brightness;
  state.drawerBright = l.drawerBright;
  state.drawerLight = l.drawerLight;
  memcpy(state.ledColor, l.color, sizeof l.color);
  memcpy(state.ledFx, l.fx, sizeof l.fx);
  memcpy(state.ledFxAmt, l.amt, sizeof l.amt);
  memcpy(state.ledFxSpeed, l.spd, sizeof l.spd);
  for (auto& f : state.ledFx) if (f >= (uint8_t)shantyman::LightFx::Count) f = 0;
  for (auto& v : state.ledFxAmt) v = min<uint8_t>(v, 100);
  for (auto& v : state.ledFxSpeed) v = min<uint8_t>(v, 100);
  for (int a = 0; a < AMB_COUNT; a++) {  // the look only: each zone's setup stays
    AmbientLight& L = state.amb[a];
    const auto& z = l.amb[a];
    L.on = z.on; L.bright = z.bright < 5 ? 5 : z.bright; L.color = z.color;
    L.fx = z.fx < (uint8_t)shantyman::LightFx::Count ? z.fx : 0; L.amt = min<uint8_t>(z.amt, 100); L.spd = min<uint8_t>(z.spd, 100);
  }
}
void lookToJson(const LightLook& l, JsonObject o) {
  o["bright"] = l.brightness;
  o["drawerLight"] = l.drawerLight;
  o["drawerBright"] = l.drawerBright;
  JsonArray c = o["color"].to<JsonArray>(), fx = o["fx"].to<JsonArray>(), amt = o["amt"].to<JsonArray>(), spd = o["spd"].to<JsonArray>();
  for (int m = 0; m < 7; m++) {
    JsonArray pair = c.add<JsonArray>();
    pair.add(l.color[m][0]);
    pair.add(l.color[m][1]);
    fx.add(shantyman::lightFxName((shantyman::LightFx)l.fx[m]));
    amt.add(l.amt[m]);
    spd.add(l.spd[m]);
  }
  JsonObject zs = o["zones"].to<JsonObject>();
  for (int a = 0; a < AMB_COUNT; a++) {
    const auto& z = l.amb[a];
    JsonObject x = zs[ambName(a)].to<JsonObject>();
    x["on"] = z.on;
    x["bright"] = z.bright;
    x["color"] = z.color;
    x["fx"] = shantyman::lightFxName((shantyman::LightFx)z.fx);
    x["amt"] = z.amt;
    x["spd"] = z.spd;
  }
}
void lookFromJson(JsonObjectConst o, LightLook& l) {
  l.version = 1;
  l.brightness = constrain((int)(o["bright"] | (int)l.brightness), 0, 255);
  l.drawerLight = o["drawerLight"] | l.drawerLight;
  l.drawerBright = constrain((int)(o["drawerBright"] | (int)l.drawerBright), 10, 255);
  for (int m = 0; m < 7; m++) {
    for (int k = 0; k < 2; k++) l.color[m][k] = o["color"][m][k] | l.color[m][k];
    shantyman::LightFx f;
    if (shantyman::lightFxFromName(o["fx"][m] | "", f)) l.fx[m] = (uint8_t)f;
    if (o["amt"][m].is<int>()) l.amt[m] = constrain((int)o["amt"][m], 0, 100);
    if (o["spd"][m].is<int>()) l.spd[m] = constrain((int)o["spd"][m], 0, 100);
  }
  for (int a = 0; a < AMB_COUNT; a++) {
    JsonObjectConst x = o["zones"][ambName(a)];
    if (x.isNull()) continue;
    auto& z = l.amb[a];
    z.on = x["on"] | z.on;
    z.bright = constrain((int)(x["bright"] | (int)z.bright), 5, 255);
    z.color = x["color"] | z.color;
    shantyman::LightFx f;
    if (shantyman::lightFxFromName(x["fx"] | "", f)) z.fx = (uint8_t)f;
    z.amt = constrain((int)(x["amt"] | (int)z.amt), 0, 100);
    z.spd = constrain((int)(x["spd"] | (int)z.spd), 0, 100);
  }
}

LightLook captureLightLook() { return captureLook(); }
void applyLightLook(const LightLook& l) { applyLook(l); touchState(); }

static LightLook savedOther;  // as last written, so an unchanged look isn't written again
static bool looksMoved = false;

bool lightsShowFor(bool on) {
  if (state.lookIsOn == on) return false;
  LightLook showing = captureLook();
  applyLook(state.otherLook);
  state.otherLook = showing;
  state.lookIsOn = on;
  touchState();
  return true;
}

static int8_t validPin(int8_t p) { return p >= 0 && p < SOC_GPIO_PIN_COUNT ? p : -1; }  // -1 = none

void stateLoad() {
  migrateOldSettings();
  prefs.begin("shantyman", true);
  state.power = prefs.getBool("power", false);
  state.source = static_cast<Source>(prefs.getUChar("source", 0));
  if (state.source > Source::Tv) state.source = Source::Radio;
  state.band = static_cast<Band>(prefs.getUChar("band", 2) % BAND_COUNT);
  for (int b = 0; b < BAND_COUNT; b++) {
    char key[8];
    snprintf(key, sizeof key, "khz%d", b);
    state.khz[b] = shantyman::clampToBand(static_cast<Band>(b), prefs.getUInt(key, state.khz[b]));
    snprintf(key, sizeof key, "fav%d", b);
    uint32_t buf[8];
    size_t n = prefs.getBytes(key, buf, sizeof buf) / sizeof(uint32_t);
    state.favorites[b].assign(buf, buf + n);
  }
  // Saved values are checked like the app's: a damaged or old store can't put them out of range.
  state.volume = constrain(prefs.getInt("vol", 25), 0, 100);
  state.treble = constrain((int)prefs.getChar("treble", 0), -10, 10);
  state.bass = constrain((int)prefs.getChar("bass", 0), -10, 10);
  state.subOn = prefs.getBool("sub", true);
  state.profile = prefs.getUChar("profile", 0);
  state.brightness = prefs.getUChar("bright", 180);
  state.drawerLight = prefs.getBool("drwLight", true);
  state.drawerBright = prefs.getUChar("drwBright", 160);
  state.tunerBands = prefs.getUChar("tunerBands", 0x07) & 0x07;
  state.ledSw = min<uint16_t>(prefs.getUShort("ledSw", LED_SW_COUNT), LED_MAX);
  state.ledAm = min<uint16_t>(prefs.getUShort("ledAm", LED_AM_COUNT), LED_MAX);
  state.ledDrawer = min<uint16_t>(prefs.getUShort("ledDrw", LED_DRAWER_COUNT), LED_MAX);
  uint8_t oldRev = prefs.getUChar("ledRev", 0);
  state.ledRev = oldRev & 0x07;
  for (int a = 0; a < AMB_COUNT; a++) {  // keys: backOn, backAlw, ... / flrOn, ... / z2On, ...
    char p[6];
    if (a == AMB_FLOOR) strcpy(p, "flr"); else if (a == AMB_BACK) strcpy(p, "back"); else snprintf(p, sizeof p, "z%d", a);
    char k[16];
    AmbientLight& L = state.amb[a];
    snprintf(k, sizeof k, "%sUse", p);
    if (prefs.isKey(k)) {
      L.used = prefs.getBool(k, false);
      snprintf(k, sizeof k, "%sNm", p); prefs.getString(k, L.name, sizeof L.name);
      snprintf(k, sizeof k, "%sN", p); L.leds = min<uint16_t>(prefs.getUShort(k, 0), LED_MAX);
      snprintf(k, sizeof k, "%sRev", p); L.rev = prefs.getBool(k, false);
      snprintf(k, sizeof k, "%sOut", p); L.out = (AmbOut)(prefs.getUChar(k, 0) & 1);
      snprintf(k, sizeof k, "%sPin", p); L.pin = validPin(prefs.getChar(k, -1));
      snprintf(k, sizeof k, "%sDPin", p); L.dataPin = L.out == AmbOut::Strip ? validPin(prefs.getChar(k, -1)) : -1;
      snprintf(k, sizeof k, "%sRgb", p); L.rgb = L.dataPin >= 0 && prefs.getBool(k, false);
    } else if (a == AMB_BACK || a == AMB_FLOOR) {  // from the first builds' fixed back-wall and floor glows
      int n = a == AMB_FLOOR ? prefs.getUShort("ledFloor", LED_FLOOR_COUNT)
                             : prefs.getUShort("ledBackL", LED_BACK_SIDE_COUNT) + prefs.getUShort("ledBack", LED_BACK_COUNT) + prefs.getUShort("ledBackR", LED_BACK_SIDE_COUNT);
      if (n > 0) {
        L.used = true;
        L.leds = n;
        strcpy(L.name, a == AMB_FLOOR ? "Floor glow" : "Back-wall glow");
        L.rev = a == AMB_FLOOR ? (oldRev >> 6 & 1) : (oldRev >> 4 & 1);
      }
    }
    snprintf(k, sizeof k, "%sOn", p); L.on = prefs.getBool(k, false);
    snprintf(k, sizeof k, "%sAlw", p); L.always = prefs.getBool(k, false);
    snprintf(k, sizeof k, "%sBr", p); L.bright = prefs.getUChar(k, 120);
    snprintf(k, sizeof k, "%sCol", p); L.color = prefs.getUInt(k, 0x2A0A00FF);
    snprintf(k, sizeof k, "%sFx", p); L.fx = prefs.getUChar(k, 0);
    if (L.fx >= (uint8_t)shantyman::LightFx::Count) L.fx = 0;
    if (L.fx >= (uint8_t)shantyman::LightFx::Count) L.fx = 0;
    snprintf(k, sizeof k, "%sAmt", p); L.amt = min<uint8_t>(prefs.getUChar(k, 60), 100);
    snprintf(k, sizeof k, "%sSpd", p); L.spd = min<uint8_t>(prefs.getUChar(k, 50), 100);
  }
  memcpy(state.ledColor, LED_COLOR_DEFAULTS, sizeof(state.ledColor));
  if (prefs.getBytesLength("ledFx") == sizeof(state.ledFx)) prefs.getBytes("ledFx", state.ledFx, sizeof(state.ledFx));
  if (prefs.getBytesLength("ledFxAmt") == sizeof(state.ledFxAmt))
    prefs.getBytes("ledFxAmt", state.ledFxAmt, sizeof(state.ledFxAmt));
  if (prefs.getBytesLength("ledFxSpd") == sizeof(state.ledFxSpeed))
    prefs.getBytes("ledFxSpd", state.ledFxSpeed, sizeof(state.ledFxSpeed));
  for (int m = 0; m < 7; m++) {
    if (state.ledFx[m] >= (uint8_t)shantyman::LightFx::Count) state.ledFx[m] = 0;
    state.ledFxAmt[m] = min<uint8_t>(state.ledFxAmt[m], 100);
    state.ledFxSpeed[m] = min<uint8_t>(state.ledFxSpeed[m], 100);
  }
  for (auto& f : state.ledFx) if (f >= (uint8_t)shantyman::LightFx::Count) f = 0;
  if (prefs.getBytesLength("ledColor") == sizeof(state.ledColor))
    prefs.getBytes("ledColor", state.ledColor, sizeof(state.ledColor));
  // The other look (see LightLook). First start with this build: the look so far is the on look;
  // the off look is the same with each zone lit only if it was set to stay lit with the radio off
  // (and the dial in its "Radio off" color, as before).
  if (prefs.getBytesLength("lkOther") == sizeof(LightLook)) {
    prefs.getBytes("lkOther", &state.otherLook, sizeof(LightLook));
    savedOther = state.otherLook;
    state.lookIsOn = prefs.getBool("lkFor", state.power);
    if (state.otherLook.version != 1) state.otherLook = captureLook();
  } else {
    LightLook on = captureLook(), off = on;
    for (int a = 0; a < AMB_COUNT; a++) off.amb[a].on = state.amb[a].always;
    if (state.power) state.otherLook = off, state.lookIsOn = true;
    else applyLook(off), state.otherLook = on, state.lookIsOn = false;
    looksMoved = true;
  }
  for (auto& L : state.amb) L.always = false;
  if (state.lookIsOn != state.power) {  // power cut between saves: show the look that fits
    LightLook showing = captureLook();
    applyLook(state.otherLook);
    state.otherLook = showing;
    state.lookIsOn = state.power;
    looksMoved = true;
  }
  int chain = state.ledSw + state.ledAm + state.ledDrawer;
  for (int a = 0; a < AMB_COUNT; a++) chain += state.ambLeds(a);
  if (chain > LED_MAX) {
    for (auto& L : state.amb) L.leds = 0;
    state.ledSw = LED_SW_COUNT;
    state.ledAm = LED_AM_COUNT;
    state.ledDrawer = LED_DRAWER_COUNT;
  }
  state.balance = constrain((int)prefs.getChar("bal", 0), -100, 100);
  state.channelMode = prefs.getUChar("chMode", 0) % 4;
  state.subCross = constrain((int)prefs.getUChar("subX", 80), 30, 250);
  state.subPhase180 = prefs.getBool("subPh", false);
  state.subDelay = constrain((int)prefs.getShort("subDly", 0), -200, 200);
  state.bassToMains = prefs.getBool("bassMain", false);
  state.roomOutput = prefs.getBool("roomOut", false);
  state.fixedVolume = prefs.getBool("fixVol", false);
  state.tvInput = min<uint8_t>(prefs.getUChar("tvIn", 0), 4);
  if (state.source == Source::Tv && !state.tvInput) state.source = Source::Radio;
  state.hasPhono = prefs.getBool("hasPhono", true);
  state.hasSub = prefs.getBool("hasSub", true);
  if (state.source == Source::Phono && !state.hasPhono) state.source = Source::Radio;
  state.castWake = prefs.getBool("castWake", true);
  state.castOffMin = constrain(prefs.getUChar("castOff", 15), 1, 240);
  state.profileDefault = prefs.getString("profDef", "");
  state.wiimName = prefs.getString("wiimName", "");
  state.volStep = constrain(prefs.getUChar("volStep", 1), 1, 10);
  state.guestOn = prefs.getBool("gOn", true);
  state.guestOpen = prefs.getBool("gOpen", false);
  state.guestMaxVol = constrain(prefs.getUChar("gMaxV", 70), 5, 100);
  state.guestHours = constrain(prefs.getUChar("gHrs", 24), 0, 168);  // 0: codes don't run out
  if (prefs.isKey("gKey")) {  // the old shared daily code: gone, so cards printed with it stop working
    prefs.remove("gKey");
    prefs.remove("gRotD");
    prefs.remove("gDay");
  }
  state.announce = prefs.getBool("annc", false);
  state.internetIdx = prefs.getUChar("netIdx", 0);
  state.announceOnPower = prefs.getBool("anncPwr", false);
  state.announceEvents = prefs.getBool("anncEv", false);
  state.announceVol = min<int>(prefs.getUChar("anncVol", 35), 100);
  state.announceVoice = announce::savedVoice(prefs.getString("anncV", "").c_str());
  state.zip = prefs.getString("zip", "");
  state.tz = prefs.getString("tz", "UTC0");
  state.tzName = prefs.getString("tzName", "UTC");
  state.alarmOn = prefs.getBool("alOn", false);
  state.alarmMinute = prefs.getUShort("alMin", 7 * 60) % 1440;
  state.alarmDays = prefs.getUChar("alDays", 0x3E) & 0x7F;
  state.alarmBand = prefs.getUChar("alBand", 2) % BAND_COUNT;
  state.alarmKhz = prefs.getUInt("alKhz", 0);
  state.alarmVolume = constrain((int)prefs.getUChar("alVol", 20), 1, 100);
  state.alarmRampSec = min<uint16_t>(prefs.getUShort("alRamp", 60), 600);
  prefs.end();
}

static void stateSave() {
  prefs.begin("shantyman", false);
  prefs.putBool("power", state.power);
  prefs.putUChar("source", static_cast<uint8_t>(state.source));
  prefs.putUChar("band", static_cast<uint8_t>(state.band));
  prefs.putUChar("netIdx", state.internetIdx);
  for (int b = 0; b < BAND_COUNT; b++) {
    char key[8];
    snprintf(key, sizeof key, "khz%d", b);
    prefs.putUInt(key, state.khz[b]);
    snprintf(key, sizeof key, "fav%d", b);
    size_t n = std::min<size_t>(state.favorites[b].size(), 8);
    prefs.putBytes(key, state.favorites[b].data(), n * sizeof(uint32_t));
  }
  prefs.putInt("vol", state.volume);
  prefs.putChar("treble", state.treble);
  prefs.putChar("bass", state.bass);
  prefs.putBool("sub", state.subOn);
  prefs.putUChar("profile", state.profile);
  prefs.putUChar("bright", state.brightness);
  prefs.putBool("drwLight", state.drawerLight);
  prefs.putUChar("drwBright", state.drawerBright);
  prefs.putUChar("tunerBands", state.tunerBands);
  prefs.putUShort("ledSw", state.ledSw);
  prefs.putUShort("ledAm", state.ledAm);
  prefs.putUShort("ledDrw", state.ledDrawer);
  prefs.putUChar("ledRev", state.ledRev);
  for (int a = 0; a < AMB_COUNT; a++) {
    char p[6];
    if (a == AMB_FLOOR) strcpy(p, "flr"); else if (a == AMB_BACK) strcpy(p, "back"); else snprintf(p, sizeof p, "z%d", a);
    char k[16];
    const AmbientLight& L = state.amb[a];
    snprintf(k, sizeof k, "%sUse", p); prefs.putBool(k, L.used);
    snprintf(k, sizeof k, "%sNm", p); prefs.putString(k, L.name);
    snprintf(k, sizeof k, "%sN", p); prefs.putUShort(k, L.leds);
    snprintf(k, sizeof k, "%sRev", p); prefs.putBool(k, L.rev);
    snprintf(k, sizeof k, "%sOut", p); prefs.putUChar(k, (uint8_t)L.out);
    snprintf(k, sizeof k, "%sPin", p); prefs.putChar(k, L.pin);
    snprintf(k, sizeof k, "%sDPin", p); prefs.putChar(k, L.dataPin);
    snprintf(k, sizeof k, "%sRgb", p); prefs.putBool(k, L.rgb);
    snprintf(k, sizeof k, "%sOn", p); prefs.putBool(k, L.on);
    snprintf(k, sizeof k, "%sAlw", p); prefs.putBool(k, L.always);
    snprintf(k, sizeof k, "%sBr", p); prefs.putUChar(k, L.bright);
    snprintf(k, sizeof k, "%sCol", p); prefs.putUInt(k, L.color);
    snprintf(k, sizeof k, "%sFx", p); prefs.putUChar(k, L.fx);
    snprintf(k, sizeof k, "%sAmt", p); prefs.putUChar(k, L.amt);
    snprintf(k, sizeof k, "%sSpd", p); prefs.putUChar(k, L.spd);
  }
  prefs.putBool("lkFor", state.lookIsOn);
  if (memcmp(&state.otherLook, &savedOther, sizeof(LightLook))) {
    prefs.putBytes("lkOther", &state.otherLook, sizeof(LightLook));
    savedOther = state.otherLook;
  }
  prefs.putBytes("ledColor", state.ledColor, sizeof(state.ledColor));
  prefs.putBytes("ledFx", state.ledFx, sizeof(state.ledFx));
  prefs.putBytes("ledFxAmt", state.ledFxAmt, sizeof(state.ledFxAmt));
  prefs.putBytes("ledFxSpd", state.ledFxSpeed, sizeof(state.ledFxSpeed));
  prefs.putChar("bal", state.balance);
  prefs.putUChar("chMode", state.channelMode);
  prefs.putUChar("subX", state.subCross);
  prefs.putBool("subPh", state.subPhase180);
  prefs.putShort("subDly", state.subDelay);
  prefs.putBool("bassMain", state.bassToMains);
  prefs.putBool("roomOut", state.roomOutput);
  prefs.putBool("fixVol", state.fixedVolume);
  prefs.putUChar("tvIn", state.tvInput);
  prefs.putBool("hasPhono", state.hasPhono);
  prefs.putBool("hasSub", state.hasSub);
  prefs.putBool("castWake", state.castWake);
  prefs.putUChar("castOff", state.castOffMin);
  if (prefs.getString("profDef", "") != state.profileDefault) prefs.putString("profDef", state.profileDefault);
  prefs.putString("wiimName", state.wiimName);
  prefs.putUChar("volStep", state.volStep);
  prefs.putBool("gOn", state.guestOn);
  prefs.putBool("gOpen", state.guestOpen);
  prefs.putUChar("gMaxV", state.guestMaxVol);
  prefs.putUChar("gHrs", state.guestHours);
  prefs.putBool("annc", state.announce);
  prefs.putBool("anncPwr", state.announceOnPower);
  prefs.putBool("anncEv", state.announceEvents);
  prefs.putUChar("anncVol", state.announceVol);
  prefs.putString("anncV", state.announceVoice);
  prefs.putString("zip", state.zip);
  prefs.putString("tz", state.tz);
  prefs.putString("tzName", state.tzName);
  prefs.putBool("alOn", state.alarmOn);
  prefs.putUShort("alMin", state.alarmMinute);
  prefs.putUChar("alDays", state.alarmDays);
  prefs.putUChar("alBand", state.alarmBand);
  prefs.putUInt("alKhz", state.alarmKhz);
  prefs.putUChar("alVol", state.alarmVolume);
  prefs.putUShort("alRamp", state.alarmRampSec);
  prefs.end();
}

void stateSaveIfDue(uint32_t now) {
  if (looksMoved) looksMoved = false, persistPending = true;  // the off look made on first start: keep it
  // Wait for 3 s of quiet so spinning a knob doesn't wear the flash.
  if (persistPending && (uint32_t)(now - lastTouch) > 3000) {
    persistPending = false;
    stateSave();
  }
}

void profilesLoad() {
  profiles.clear();
  {
    JsonDocument doc;
    if (!settings::loadJson("/profiles.json", doc)) {
      for (JsonObject p : doc["profiles"].as<JsonArray>()) {
        SoundProfile sp;
        sp.name = p["name"] | "Profile";
        sp.treble = p["treble"] | 0;
        sp.bass = p["bass"] | 0;
        sp.subOn = p["sub"] | true;
        sp.volCap = p["volCap"] | 100;
        profiles.push_back(sp);
      }
    }
  }
  if (profiles.empty()) {
    profiles = {{"Vintage", -2, 2, true, 100},
                {"Music", 1, 2, true, 100},
                {"Voice/News", 2, -3, false, 100},
                {"Late night", -1, -4, false, 40},
                {"Phono", 0, 0, true, 100}};
  }
  if (state.profile >= profiles.size()) state.profile = 0;
}

void profilesSave() {
  JsonDocument doc;
  JsonArray arr = doc["profiles"].to<JsonArray>();
  for (const auto& p : profiles) {
    JsonObject o = arr.add<JsonObject>();
    o["name"] = p.name;
    o["treble"] = p.treble;
    o["bass"] = p.bass;
    o["sub"] = p.subOn;
    o["volCap"] = p.volCap;
  }
  settings::saveJson("/profiles.json", doc);
}

void applyProfile(uint8_t index) {
  if (index >= profiles.size()) return;
  const SoundProfile& p = profiles[index];
  state.profile = index;
  state.treble = p.treble;
  state.bass = p.bass;
  state.subOn = p.subOn;
  if (state.volume > p.volCap) state.volume = p.volCap;
  state.profileModified = false;
  state.profilePulseAt = millis();
  touchState();
}
