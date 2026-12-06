#include "wxalerts.h"

#include <HTTPClient.h>
#include <LittleFS.h>
#include <WiFiClientSecure.h>

#include <algorithm>
#include <atomic>
#include <vector>

#include "announce.h"
#include "app_state.h"
#include "commands.h"
#include "config.h"
#include "fw_update.h"
#include "local_stations.h"
#include "net_task.h"
#include "netlink.h"
#include "tuner.h"
#include "tuner_logic.h"
#include "wx_alerts.h"  // lib/core: the rules

namespace wxalerts {

using shantyman::WxRules;

static const char* FILE_PATH = "/wxalerts.json";
static WxRules rules = shantyman::defaultWxRules();
static String streamUrl;  // NOAA Weather Radio stream for the local transmitter ("" = none)

struct Alert {
  String id, event, severity, headline, area, desc, instr;
  int64_t expires = 0;
  bool sound = false;  // it sounded (or would have, but for quiet hours: false)
  bool test = false;
  const char* kind = nullptr;  // set for the on-air alert tone (else from the event's name)
};
static std::vector<Alert> active;
static std::vector<String> seen;  // ids already acted on (the last 60)
static bool firstFetch = true;    // after a restart: show what's active, sound only what breaks through
static bool silenced = false;
static uint32_t flashUntil = 0;
static bool flashWarning = true;
static uint32_t powerOffAt = 0;  // a radio powered up for an alert turns off again at this time
static bool streaming = false;
static String fetchStatus = "";  // "", "ok", "outside the US", "no location", "unreachable"

// A receiver with the weather band (Si4743…): it plays the weather radio (live, instead of the
// stream) and listens for the station's alert tone whenever it isn't busy with another band.
static bool weatherBand() { return tuner::hasWeatherBand(); }
static uint32_t wbPicked = 0, wbPickedAt = 0;  // the clearest channel here (when set to pick)
static uint32_t wbChannel() {
  if (rules.wbChannel) return shantyman::wbChannelKhz(rules.wbChannel);
  return wbPicked ? wbPicked : shantyman::wbChannelKhz(1);
}
// The receiver's free: not playing a radio band (or scanning).
static bool tunerFree() { return tuner::fitted() && !tuner::scanning() && !(state.power && state.source == Source::Radio && !streaming); }

// ---------- settings
static void rulesToJson(JsonObject o) {
  o["on"] = rules.on;
  JsonObject k = o["byKind"].to<JsonObject>();
  for (int i = 0; i < shantyman::WX_KINDS; i++) k[shantyman::wxKindName((shantyman::WxKind)i)] = rules.byKind[i];
  JsonArray e = o["byEvent"].to<JsonArray>();
  for (auto& x : rules.byEvent) {
    JsonObject r = e.add<JsonObject>();
    r["event"] = x.event.c_str();
    r["acts"] = x.acts;
  }
  o["quietOn"] = rules.quietOn;
  o["quietStart"] = rules.quietStart;
  o["quietEnd"] = rules.quietEnd;
  o["quietDays"] = rules.quietDays;
  o["quietWhenOn"] = rules.quietWhenOn;
  o["volume"] = rules.volume;
  o["wakeMinutes"] = rules.wakeMinutes;
  o["stream"] = streamUrl;
  o["onAir"] = rules.onAir;
  o["wbChannel"] = rules.wbChannel;
}

static bool rulesFromJson(JsonVariantConst in, String& err) {
  WxRules r = rules;
  r.on = in["on"] | r.on;
  for (int i = 0; i < shantyman::WX_KINDS; i++) {
    JsonVariantConst v = in["byKind"][shantyman::wxKindName((shantyman::WxKind)i)];
    if (v.is<int>()) r.byKind[i] = (uint8_t)(v.as<int>() & 0x1F);
  }
  if (in["byEvent"].is<JsonArrayConst>()) {
    r.byEvent.clear();
    for (JsonObjectConst x : in["byEvent"].as<JsonArrayConst>()) {
      String ev = x["event"] | "";
      ev.trim();
      if (!ev.length() || ev.length() > 60 || r.byEvent.size() >= 60) continue;
      r.byEvent.push_back({ev.c_str(), (uint8_t)((x["acts"] | 1) & 0x1F)});
    }
  }
  r.quietOn = in["quietOn"] | r.quietOn;
  r.quietStart = constrain((int)(in["quietStart"] | (int)r.quietStart), 0, 1439);
  r.quietEnd = constrain((int)(in["quietEnd"] | (int)r.quietEnd), 0, 1439);
  r.quietDays = (uint8_t)((in["quietDays"] | (int)r.quietDays) & 0x7F);
  r.quietWhenOn = in["quietWhenOn"] | r.quietWhenOn;
  r.volume = constrain((int)(in["volume"] | (int)r.volume), 5, 100);
  r.wakeMinutes = constrain((int)(in["wakeMinutes"] | (int)r.wakeMinutes), 0, 240);
  if (in["onAir"].is<int>()) r.onAir = (uint8_t)((in["onAir"].as<int>() & 0x1F) | shantyman::WX_SHOW);
  if (in["wbChannel"].is<int>()) r.wbChannel = constrain(in["wbChannel"].as<int>(), 0, 7);
  if (in["stream"].is<const char*>()) {
    String u = (const char*)in["stream"];
    u.trim();
    if (u.length() && !(u.startsWith("http://") || u.startsWith("https://"))) return err = "The stream address starts with http:// or https://.", false;
    if (u.length() > 300) return err = "That address is too long.", false;
    streamUrl = u;
  }
  rules = r;
  return true;
}

static void save() {
  JsonDocument d;
  rulesToJson(d.to<JsonObject>());
  File f = LittleFS.open(FILE_PATH, "w");
  if (!f) return;
  serializeJson(d, f);
  f.close();
}

void begin() {
  File f = LittleFS.open(FILE_PATH, "r");
  if (!f) return;
  JsonDocument d;
  String err;
  if (!deserializeJson(d, f)) rulesFromJson(d.as<JsonVariantConst>(), err);
  f.close();
}

bool setConfig(JsonVariantConst in, String& err) {
  if (!rulesFromJson(in, err)) return false;
  save();
  touchState(false);
  return true;
}
void addConfig(JsonObject o) {
  rulesToJson(o);
  o["status"] = fetchStatus;
  o["band"] = weatherBand();
  if (weatherBand()) o["wbPicked"] = wbPicked;
}
void exportJson(JsonObject o) { rulesToJson(o); }
void importJson(JsonObjectConst o) {
  String err;
  rules = shantyman::defaultWxRules();
  streamUrl = "";
  if (!o.isNull()) rulesFromJson(o, err);
  save();
}

// ---------- fetching (a background task, like weather.cpp)
struct Got {
  std::vector<Alert> list;
  bool ok = false;
  int code = 0;
};
static Got got;
static std::atomic<bool> busy{false}, done{false};
static double wantLat, wantLon;

static String clip(const char* s, size_t n) {
  String o = s ? s : "";
  o.replace("\n\n", "\x01");  // paragraphs stay, line wrapping goes
  o.replace("\n", " ");
  o.replace("\x01", "\n\n");
  if (o.length() > n) o = o.substring(0, n - 1) + "…";
  return o;
}

static void task(void*) {
  Got g;
  char url[160];
  snprintf(url, sizeof url, "https://api.weather.gov/alerts/active?point=%.4f,%.4f", wantLat, wantLon);
  WiFiClientSecure tls;
  tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  HTTPClient http;
  http.setTimeout(12000);
  // The NWS asks every app to say who it is.
  http.setUserAgent("ShantymanRadio/" FW_VERSION " (github.com/sagron/philco-radio)");
  if (http.begin(tls, url)) {
    http.addHeader("Accept", "application/geo+json");
    g.code = http.GET();
    if (g.code == 200) {
      JsonDocument filter;
      JsonObject p = filter["features"][0]["properties"].to<JsonObject>();
      for (const char* k : {"id", "event", "severity", "headline", "areaDesc", "description", "instruction", "expires", "ends", "status", "messageType"})
        p[k] = true;
      JsonDocument d;
      if (!deserializeJson(d, http.getStream(), DeserializationOption::Filter(filter))) {
        g.ok = true;
        for (JsonObject f : d["features"].as<JsonArray>()) {
          JsonObject q = f["properties"];
          if (strcmp(q["status"] | "", "Actual") || !strcmp(q["messageType"] | "", "Cancel")) continue;  // tests, exercises, cancellations
          if (g.list.size() >= 8) break;
          Alert a;
          a.id = q["id"] | "";
          a.event = clip(q["event"] | "Weather alert", 60);
          a.severity = q["severity"] | "";
          a.headline = clip(q["headline"] | "", 200);
          a.area = clip(q["areaDesc"] | "", 200);
          a.desc = clip(q["description"] | "", 900);
          a.instr = clip(q["instruction"] | "", 500);
          int64_t ends = shantyman::wxParseTime(q["ends"] | ""), exp = shantyman::wxParseTime(q["expires"] | "");
          a.expires = ends > exp ? ends : exp;
          if (a.id.length()) g.list.push_back(a);
        }
      }
    }
    http.end();
  }
  got = g;
  done = true;
  busy = false;
  vTaskDelete(nullptr);
}

// ---------- acting on alerts
static bool localNow(int& wday, int& minute) {
  time_t t = time(nullptr);
  if (t < 1700000000) return false;
  struct tm lt;
  localtime_r(&t, &lt);
  wday = lt.tm_wday;
  minute = lt.tm_hour * 60 + lt.tm_min;
  return true;
}

static void sound(const String& event, bool wake, uint32_t now) {
  silenced = false;
  bool wasOff = !state.power;
  if (wasOff) cmd::setPower(true);
  announce::alert(shantyman::wxClip(event.c_str()), rules.volume);
  if (wake && (streamUrl.length() || weatherBand())) {
    if (weatherBand()) {
      playStream();  // the receiver switches over now; the clips play first through the WiiM
    } else {
      net::post(net::JobType::PlayUrl, streamUrl.c_str());  // after the alert: the weather radio
      streaming = true;
      state.nowPlaying = "NOAA Weather Radio";
    }
    cmd::setVolume(rules.volume);  // a woken radio plays it at the alert volume
  } else if (!wasOff || wake) {
    cmd::resumeSource();  // back to what was playing (queued after the clips)
  }
  // Powered up just for this: off again once the clips are done; woken, after the weather radio
  // (or the source) has played wakeMinutes (0: it stays on until someone turns it off).
  if (wasOff && !wake) powerOffAt = (now + 25000UL) | 1;
  else if (wasOff && wake && rules.wakeMinutes) powerOffAt = (now + rules.wakeMinutes * 60000UL) | 1;
}

static void act(Alert& a, uint32_t now) {
  int wday = 0, minute = 12 * 60;
  localNow(wday, minute);
  shantyman::WxDecision d = shantyman::wxDecide(rules, a.event.c_str(), state.power, wday, minute);
  if (firstFetch && !(shantyman::wxActions(rules, a.event.c_str()) & shantyman::WX_BREAK)) d.sound = d.wake = false;  // already going before a restart
  if (d.flash) {
    flashUntil = (now + 120000UL) | 1;
    flashWarning = shantyman::wxKind(a.event.c_str()) == shantyman::WxKind::Warning;
  }
  a.sound = d.sound;
  if (d.sound) sound(a.event, d.wake, now);
  log_i("wx: %s (%s)%s%s", a.event.c_str(), a.area.c_str(), d.sound ? " — sounding" : "", d.wake ? ", waking" : "");
}

void userActed() { powerOffAt = 0; }  // someone's using it now: it stays on

void silence() {
  silenced = true;
  net::silenceAlert();
  flashUntil = 0;
  if (powerOffAt) {  // it powered up for the alert: back off
    powerOffAt = 0;
    streamStopped();
    if (state.power) cmd::setPower(false);
  }
  touchState(false);
}

// The weather radio station sounded its 1050 Hz alert tone (it does before warnings and watches).
// What it means comes from the NWS alerts; meanwhile the radio does what onAir says.
static void onAirTone(uint32_t now) {
  int wday = 0, minute = 12 * 60;
  localNow(wday, minute);
  shantyman::WxDecision d = shantyman::wxDecideActs(rules, rules.onAir, state.power, wday, minute);
  Alert a;
  a.id = "onair-" + String(now);
  a.event = "Alert on NOAA Weather Radio";
  a.kind = "warning";
  a.area = String((wbChannel() / 1000.0f), 3) + " MHz";
  a.headline = "The weather radio station sounded its alert tone.";
  a.desc = "Listen to the weather radio for what it's about. The National Weather Service alert shows here too once it's out.";
  a.expires = time(nullptr) > 1700000000 ? time(nullptr) + 15 * 60 : 0;
  a.sound = d.sound;
  if (d.flash) flashUntil = (now + 120000UL) | 1, flashWarning = true;
  if (d.sound) {
    silenced = false;
    bool wasOff = !state.power;
    if (!wasOff) announce::alert("wx-alert", rules.volume);  // someone's listening: say so first
    playStream();                                             // then the live broadcast
    if (wasOff || d.wake) cmd::setVolume(rules.volume);
    if (wasOff) powerOffAt = (now + (d.wake ? (rules.wakeMinutes ? rules.wakeMinutes * 60000UL : 0) : 120000UL)) | 1;
    if (wasOff && d.wake && !rules.wakeMinutes) powerOffAt = 0;
  }
  active.insert(active.begin(), a);
  log_i("wx: alert tone on %lu kHz%s", (unsigned long)wbChannel(), d.sound ? " — playing it" : "");
  touchState(false);
}

void test() {
  Alert a;
  a.id = "test-" + String(millis());
  a.event = "Tornado Warning";
  a.severity = "Extreme";
  a.headline = "TEST: this is a test of the radio's weather alerts. No action needed.";
  a.area = "Test";
  a.desc = "A test alert started from Settings. It acts as a real Tornado Warning would, with your settings.";
  a.expires = time(nullptr) + 300;
  a.test = true;
  uint32_t now = millis();
  bool wasFirst = firstFetch;
  firstFetch = false;
  act(a, now);
  firstFetch = wasFirst;
  active.insert(active.begin(), a);
  touchState(false);
}

bool playStream() {
  if (!streamUrl.length() && !weatherBand()) return false;
  if (!state.power) cmd::setPower(true);
  streaming = true;
  if (weatherBand()) {  // live from the receiver, through the WiiM's line input
    tuner::route(true);
    tuner::wbTune(wbChannel());
    tuner::mute(false);
    net::post(net::JobType::SwitchMode, "line-in");
  } else {
    net::post(net::JobType::PlayUrl, streamUrl.c_str());
  }
  state.nowPlaying = "NOAA Weather Radio";
  touchState(false);
  return true;
}
void streamStopped() {
  if (!streaming) return;
  streaming = false;
  if (weatherBand()) {
    tuner::mute(true);
    tuner::route(false);  // what's picked next sets it as it needs
  }
  touchState(false);
}
bool streamPlaying() { return streaming; }

bool flashing(uint32_t now, bool& warning) {
  if (!flashUntil || (int32_t)(now - flashUntil) >= 0) return false;
  warning = flashWarning;
  return true;
}

void loop(uint32_t now) {
  if (powerOffAt && (int32_t)(now - powerOffAt) >= 0) {
    powerOffAt = 0;
    if (state.power) cmd::setPower(false);
    streaming = false;
  }
  if (!state.power && streaming) streaming = false;
  // Expired alerts go.
  time_t t = time(nullptr);
  size_t before = active.size();
  active.erase(std::remove_if(active.begin(), active.end(), [&](const Alert& a) { return a.expires && t > 1700000000 && a.expires < t; }), active.end());
  if (active.size() != before) touchState(false);

  if (done.exchange(false)) {
    if (got.ok) {
      fetchStatus = "ok";
      std::vector<Alert> next;
      for (auto& a : active)
        if (a.test || a.id.startsWith("onair-")) next.push_back(a);  // tests and on-air tones stay their time
      for (auto& g : got.list) {
        bool known = std::find(seen.begin(), seen.end(), g.id) != seen.end();
        Alert a = g;
        for (auto& o : active)
          if (o.id == g.id) a.sound = o.sound;
        if (!known) {
          act(a, now);
          seen.push_back(g.id);
          if (seen.size() > 60) seen.erase(seen.begin());
        }
        next.push_back(a);
      }
      active = next;
      firstFetch = false;
    } else {
      fetchStatus = got.code == 400 || got.code == 404 ? "outside the US" : "unreachable";
    }
    touchState(false);
  }

  // The weather band: listen for the alert tone whenever the receiver's free (muted unless playing).
  if (weatherBand() && rules.on) {
    if (!rules.wbChannel && tunerFree() && !streaming && (!wbPicked || now - wbPickedAt > 24UL * 3600 * 1000)) {
      wbPicked = tuner::wbStrongest();  // once a day: the clearest channel here
      wbPickedAt = now | 1;
      if (!wbPicked) wbPicked = shantyman::wbChannelKhz(1);
    }
    static bool toneWas = false;
    static uint32_t lastTone = 0;
    if ((tunerFree() || streaming) && (rules.onAir & ~shantyman::WX_SHOW)) {
      if (!tuner::wbActive() || tuner::wbKhz() != wbChannel()) {
        if (!streaming) tuner::mute(true);
        tuner::wbTune(wbChannel());
      }
      tuner::poll(now);
      bool tone = tuner::wbTone();
      if (tone && !toneWas && (!lastTone || now - lastTone > 120000UL)) {
        lastTone = now | 1;
        onAirTone(now);
      }
      toneWas = tone;
    } else {
      toneWas = false;
    }
  }

  if (!rules.on || busy || !netlink::up()) return;
  static uint32_t last = 0;
  if (last && now - last < 120000UL) return;
  double lat, lon;
  String label, cc;
  if (!local::systemLocation(lat, lon, label, cc)) {
    if (fetchStatus != "no location") fetchStatus = "no location", touchState(false);
    return;
  }
  last = now | 1;
  wantLat = lat;
  wantLon = lon;
  busy = true;
  if (xTaskCreatePinnedToCore(task, "wxalerts", 12288, nullptr, 1, nullptr, 0) != pdPASS) busy = false;
}

void addState(JsonObject d) {
  JsonArray a = d["wxAlerts"].to<JsonArray>();
  for (auto& x : active) {
    JsonObject o = a.add<JsonObject>();
    o["id"] = x.id;
    o["event"] = x.event;
    o["kind"] = x.kind ? x.kind : shantyman::wxKindName(shantyman::wxKind(x.event.c_str()));
    o["severity"] = x.severity;
    o["headline"] = x.headline;
    o["area"] = x.area;
    if (x.desc.length()) o["desc"] = x.desc;
    if (x.instr.length()) o["instr"] = x.instr;
    o["expires"] = x.expires;
    if (x.test) o["test"] = true;
  }
  d["wxSounding"] = !silenced && (flashUntil || powerOffAt);
  d["wxStream"] = streamUrl.length() > 0 || weatherBand();
  d["wxPlaying"] = streaming;
  if (streaming && weatherBand()) d["wxKhz"] = wbChannel();
}

}  // namespace wxalerts
