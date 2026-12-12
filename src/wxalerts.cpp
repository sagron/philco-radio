#include "wxalerts.h"

#include "board_audio.h"
#include "outage.h"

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
#include "same_decoder.h"
#include "wx_alerts.h"  // lib/core: the rules
#include "wxsdr.h"
#include "wxwatch.h"
#include "settings.h"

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
// stream) and, on its own, listens for the station's alert tone whenever it isn't busy with
// another band. With the second receiver (wxwatch) fitted, that one listens all the time and
// decodes the SAME data: which alert, which counties, and when the message ends.
static bool weatherBand() { return tuner::hasWeatherBand(); }
static bool watching() { return wxwatch::fitted(); }
// The live broadcast can play: from the watching receiver (through the audio switch), else from a
// main receiver that has the weather band.
static bool liveBand() { return (watching() && wxwatch::canPlay()) || weatherBand(); }
static String ownSame;      // the radio's own county as a SAME code ("040109"), from api.weather.gov
static bool pointsDone = false;
static double pointsLat = 0, pointsLon = 0;

// An on-air alert being played: the radio switched to the broadcast and goes back when the station
// sends the end of the message (or after `limit`, if that never comes through).
static struct {
  bool active = false, autoSwitched = false, wasOff = false, wake = false;
  uint32_t at = 0, limit = 0;
} oa;
// Alerts that sounded lately, so the same one doesn't sound twice when it comes both on air and
// from the internet.
struct Recent {
  String event;
  uint32_t at;
};
static std::vector<Recent> recent;
static void soundedNow(const String& event, uint32_t now) {
  recent.push_back({event, now});
  if (recent.size() > 8) recent.erase(recent.begin());
}
static bool soundedLately(const String& event, uint32_t now) {
  for (auto& r : recent)
    if (r.event.equalsIgnoreCase(event) && now - r.at < 30UL * 60 * 1000) return true;
  return false;
}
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
  o["sameArea"] = rules.sameArea;
  o["receiver"] = rules.receiver;
  o["sameCodes"] = rules.sameCodes.c_str();
  if (ownSame.length()) o["sameOwn"] = ownSame;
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
  if (in["sameArea"].is<int>()) r.sameArea = constrain(in["sameArea"].as<int>(), 0, 2);
  if (in["receiver"].is<int>()) r.receiver = constrain(in["receiver"].as<int>(), 0, 2);
  if (in["sameCodes"].is<const char*>()) {
    String c = (const char*)in["sameCodes"];
    if (c.length() > 200) return err = "That's too many county codes.", false;
    for (size_t i = 0; i < c.length(); i++)
      if (!isdigit((unsigned char)c[i]) && !strchr(", ;", c[i])) return err = "County codes are six digits each (like 040109), separated by commas.", false;
    r.sameCodes = c.c_str();
  }
  if (in["sameOwn"].is<const char*>() && strlen(in["sameOwn"]) == 6) ownSame = (const char*)in["sameOwn"];
  if (in["stream"].is<const char*>()) {
    String u = (const char*)in["stream"];
    u.trim();
    if (u.length() && !(u.startsWith("http://") || u.startsWith("https://"))) return err = "The stream address starts with http:// or https://.", false;
    if (u.length() > 300) return err = "That address is too long.", false;
    streamUrl = u;
  }
  rules = r;
  wxwatch::setPref((wxwatch::Pref)rules.receiver);
  return true;
}

static void save() {
  JsonDocument d;
  rulesToJson(d.to<JsonObject>());
  settings::saveJson(FILE_PATH, d);
}

void begin() {
  JsonDocument d;
  String err;
  if (!settings::loadJson(FILE_PATH, d)) rulesFromJson(d.as<JsonVariantConst>(), err);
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
  o["band"] = liveBand();
  o["watcher"] = watching();
  o["rxNow"] = wxwatch::name(wxwatch::active());
  o["rxChip"] = wxwatch::chipFitted();
  o["rxSdrBuilt"] = wxsdr::built();
  o["rxSdr"] = wxwatch::sdrStatus();
  if (watching()) o["rxDb"] = wxwatch::signalDb();
  if (liveBand()) o["wbPicked"] = wbPicked;
}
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
  String same;  // the county's SAME code, when asked for
  int code = 0;
};
static Got got;
static std::atomic<bool> busy{false}, done{false};
static double wantLat, wantLon;
static bool wantPoints = false;

static String clip(const char* s, size_t n) {
  String o = s ? s : "";
  o.replace("\n\n", "\x01");  // paragraphs stay, line wrapping goes
  o.replace("\n", " ");
  o.replace("\x01", "\n\n");
  if (o.length() > n) o = o.substring(0, n - 1) + "…";
  return o;
}

static void taskWork() {
  Got g;
  char url[160];
  snprintf(url, sizeof url, "https://api.weather.gov/alerts/active?point=%.4f,%.4f", wantLat, wantLon);
  WiFiClientSecure tls;
  tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  HTTPClient http;
  http.setTimeout(12000);
  // The NWS asks every app to say who it is.
  http.setUserAgent("ShantymanRadio/" FW_VERSION " (github.com/sagron/shantyman-radio)");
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
  if (wantPoints && g.ok) {  // which county this is (for the SAME data on air): once per place
    snprintf(url, sizeof url, "https://api.weather.gov/points/%.4f,%.4f", wantLat, wantLon);
    if (http.begin(tls, url)) {
      http.addHeader("Accept", "application/geo+json");
      if (http.GET() == 200) {
        JsonDocument filter;
        filter["properties"]["county"] = true;
        JsonDocument d;
        if (!deserializeJson(d, http.getStream(), DeserializationOption::Filter(filter)))
          g.same = shantyman::sameFromNwsZone(d["properties"]["county"] | "").c_str();
      }
      http.end();
    }
  }
  got = g;
  done = true;
  busy = false;
}
static void task(void*) {
  taskWork();
  vTaskDelete(nullptr);  // the work's locals are gone by now: a task that deletes itself never runs its own destructors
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
  if (wasOff) {
    announce::Quiet q;  // it says the alert, not "Power on"
    cmd::setPower(true);
  }
  announce::alert(shantyman::wxClip(event.c_str()), rules.volume);
  if (wake && (streamUrl.length() || liveBand())) {
    if (liveBand()) {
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
  if (!a.test && soundedLately(a.event, now)) d.sound = d.wake = false;  // it came on air first
  if (d.flash) {
    flashUntil = (now + 120000UL) | 1;
    flashWarning = shantyman::wxKind(a.event.c_str()) == shantyman::WxKind::Warning;
  }
  a.sound = d.sound;
  if (d.sound) sound(a.event, d.wake, now);
  if (d.sound && !a.test) soundedNow(a.event, now);
  log_i("wx: %s (%s)%s%s", a.event.c_str(), a.area.c_str(), d.sound ? " — sounding" : "", d.wake ? ", waking" : "");
}

void userActed() { powerOffAt = 0; }  // someone's using it now: it stays on

void silence() {
  silenced = true;
  net::silenceAlert();
  boardaudio::stop();
  flashUntil = 0;
  if (powerOffAt) {  // it powered up for the alert: back off
    powerOffAt = 0;
    streamStopped();
    if (state.power) {
      announce::Quiet q;
      cmd::setPower(false);
    }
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
    oa = {true, true, wasOff, d.wake, now, 5UL * 60 * 1000};  // no end-of-message without SAME: 5 minutes
    if (wasOff) powerOffAt = (now + (d.wake ? (rules.wakeMinutes ? rules.wakeMinutes * 60000UL : 0) : 120000UL)) | 1;
    if (wasOff && d.wake && !rules.wakeMinutes) powerOffAt = 0;
  }
  active.insert(active.begin(), a);
  log_i("wx: alert tone on %lu kHz%s", (unsigned long)wbChannel(), d.sound ? " — playing it" : "");
  touchState(false);
}

// The broadcast's over (the station's end of message, or the time ran out): back to what was
// playing, or off again if it powered up for this. Someone who picked something else meanwhile
// has already ended it (streamStopped).
static void endOnAir() {
  if (!oa.active) return;
  oa.active = false;
  if (!streaming || !oa.autoSwitched) return;
  if (oa.wasOff) {
    if (oa.wake && powerOffAt) return;  // woken: it plays its wakeMinutes
    if (oa.wake && !rules.wakeMinutes) return;
    powerOffAt = 0;
    streamStopped();
    if (state.power) {
      announce::Quiet q;
      cmd::setPower(false);
    }
  } else {
    streamStopped();
    cmd::resumeSource();
  }
  log_i("wx: on-air alert over");
  touchState(false);
}

// A SAME message decoded by the watching receiver.
static void onAirSame(const shantyman::SameMessage& m, uint32_t now) {
  if (m.eom) return endOnAir();
  std::vector<std::string> mine = shantyman::wxSameCodes(rules, ownSame.c_str());
  if (!shantyman::sameCovers(m.locations, mine)) {
    log_i("wx: on-air %s for other areas (%u), not here", m.event.c_str(), (unsigned)m.locations.size());
    return;
  }
  const char* name = shantyman::sameEvent(m.event.c_str());
  String event = name ? name : "Alert on NOAA Weather Radio";
  int wday = 0, minute = 12 * 60;
  localNow(wday, minute);
  uint8_t acts = name ? shantyman::wxActions(rules, name) : shantyman::WX_SHOW | shantyman::WX_SOUND;
  shantyman::WxDecision d = shantyman::wxDecideActs(rules, (uint8_t)(acts & rules.onAir), state.power, wday, minute);
  // Tests (weekly, monthly…) act by the Test kind's settings; with nothing set they're only logged.
  bool isTest = shantyman::wxKind(event.c_str()) == shantyman::WxKind::Test;
  if (!d.show && !d.sound && !d.flash) {
    log_i("wx: on-air %s from %s (set to log only)", event.c_str(), m.sender.c_str());
    return;
  }

  Alert a;
  a.id = "onair-" + String(now);
  a.event = event;
  if (!name) a.kind = "warning";
  a.area = String(wbChannel() / 1000.0f, 3) + " MHz";
  a.headline = event + " broadcast on NOAA Weather Radio (" + m.sender.c_str() + ")." + (isTest ? " No action needed." : "");
  a.desc = m.locations.size() == 1 ? "It covers this area." : "It covers this area and " + String(m.locations.size() - 1) + " others.";
  if (!isTest) a.desc += " The National Weather Service alert shows here too once it's out.";
  time_t t = time(nullptr);
  int64_t issued = shantyman::sameIssued(m, t);
  a.expires = issued ? issued + m.purgeMinutes * 60 : (t > 1700000000 ? t + 30 * 60 : 0);
  a.sound = d.sound;
  if (d.flash) {
    flashUntil = (now + 120000UL) | 1;
    flashWarning = !isTest && shantyman::wxKind(event.c_str()) != shantyman::WxKind::Watch;
  }
  if (d.sound) {
    silenced = false;
    bool wasOff = !state.power;
    bool already = soundedLately(event, now);
    if (liveBand()) {  // the live broadcast
      if (!already) announce::alert(shantyman::wxClip(event.c_str()), rules.volume);
      playStream();
      if (wasOff || d.wake) cmd::setVolume(rules.volume);
      oa = {true, true, wasOff, d.wake, now, 10UL * 60 * 1000};
      if (wasOff) powerOffAt = d.wake && rules.wakeMinutes ? (now + rules.wakeMinutes * 60000UL) | 1 : 0;
      if (wasOff && !d.wake) powerOffAt = (now + 10UL * 60 * 1000) | 1;  // the end of message turns it off sooner
    } else if (!already) {
      sound(event, d.wake, now);  // the main receiver can't play the band: the clip, then the stream if set
    }
    soundedNow(event, now);
  }
  if (d.show || d.sound) active.insert(active.begin(), a);  // a sounding alert shows, so it can be silenced
  log_i("wx: on-air %s (%u areas, from %s)%s", event.c_str(), (unsigned)m.locations.size(), m.sender.c_str(), d.sound ? " — playing it" : "");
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
  if (outage::active()) {  // a power cut: the WiiM is off; the live broadcast on the board's own speaker
    if (!watching() || wxwatch::active() != wxwatch::Source::Chip) return false;  // only the chip's audio reaches it
    if (wxwatch::khz() != wbChannel()) wxwatch::tune(wbChannel());
    streaming = true;
    boardaudio::live(true, rules.volume);
    state.nowPlaying = "NOAA Weather Radio";
    touchState(false);
    return true;
  }
  if (!streamUrl.length() && !liveBand()) return false;
  if (!state.power) {
    announce::Quiet q;
    cmd::setPower(true);
  }
  streaming = true;
  if (watching() && wxwatch::canPlay()) {  // live from the watching receiver: the audio switch to it; the main one stays tuned
    if (wxwatch::khz() != wbChannel()) wxwatch::tune(wbChannel());
    tuner::route(true);
    wxwatch::route(true);
    net::post(net::JobType::SwitchMode, "line-in");
  } else if (weatherBand()) {  // live from the main receiver, through the WiiM's line input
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
  boardaudio::live(false, 0);
  if (watching()) {
    wxwatch::route(false);  // the main receiver to the line input again
    tuner::route(false);    // what's picked next sets it as it needs
  } else if (weatherBand()) {
    tuner::mute(true);
    tuner::route(false);
  }
  touchState(false);
}
bool streamPlaying() { return streaming; }

void outageChanged(bool out) {
  if (!streaming) return;
  streaming = false;  // played again by the route that works now
  if (out) {
    log_i("wx: power cut, the broadcast moves to the board's speaker");
  } else {
    boardaudio::live(false, 0);
    log_i("wx: power back, the broadcast moves back to the WiiM");
  }
  playStream();
}

bool flashing(uint32_t now, bool& warning) {
  if (!flashUntil || (int32_t)(now - flashUntil) >= 0) return false;
  warning = flashWarning;
  return true;
}

void loop(uint32_t now) {
  if (powerOffAt && (int32_t)(now - powerOffAt) >= 0) {
    powerOffAt = 0;
    if (state.power) {
      announce::Quiet q;
      cmd::setPower(false);
    }
    streaming = false;
  }
  if (!state.power && streaming) streaming = false;
  // Expired alerts go.
  time_t t = time(nullptr);
  size_t before = active.size();
  active.erase(std::remove_if(active.begin(), active.end(), [&](const Alert& a) { return a.expires && t > 1700000000 && a.expires < t; }), active.end());
  if (active.size() != before) touchState(false);

  if (done.exchange(false)) {
    if (got.ok && wantPoints) {
      pointsDone = true, pointsLat = wantLat, pointsLon = wantLon;
      if (got.same.length() && got.same != ownSame) {
        ownSame = got.same;
        log_i("wx: this county's SAME code is %s", ownSame.c_str());
        save();
      }
    }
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

  if (oa.active && now - oa.at > oa.limit) endOnAir();
  if (oa.active && !streaming) oa.active = false;  // someone picked something else

  // The weather receiver: told the channel even before it's working (the SDR starts on it).
  if (rules.on) wxwatch::tune(wbChannel());
  // The watching receiver: on the band all the time, the SAME data decoded.
  if (watching() && rules.on) {
    if (!rules.wbChannel && !oa.active && (!wbPicked || now - wbPickedAt > 24UL * 3600 * 1000)) {
      wbPicked = wxwatch::strongest();  // once a day: the clearest channel here
      wbPickedAt = now | 1;
      if (!wbPicked) wbPicked = shantyman::wbChannelKhz(1);
    }
    wxwatch::loop(now);
    static uint32_t lastSame = 0, lastTone = 0;
    static bool toneWas = false;
    shantyman::SameMessage m;
    while (wxwatch::take(m, now)) {
      if (!m.eom) lastSame = now | 1;
      if (rules.onAir & ~shantyman::WX_SHOW) onAirSame(m, now);
      else if (!m.eom) log_i("wx: on-air %s (on-air alerts are set to show only)", m.event.c_str());
    }
    // The tone with no SAME data decoded before it (a weak signal): as a single receiver would.
    bool tone = wxwatch::tone();
    if (tone && !toneWas && (!lastSame || now - lastSame > 60000UL) && (!lastTone || now - lastTone > 120000UL) && (rules.onAir & ~shantyman::WX_SHOW)) {
      lastTone = now | 1;
      onAirTone(now);
    }
    toneWas = tone;
  }
  // The weather band on the main receiver alone: listen for the alert tone whenever it's free
  // (muted unless playing).
  else if (weatherBand() && rules.on) {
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
  wantPoints = !pointsDone || fabs(lat - pointsLat) > 0.01 || fabs(lon - pointsLon) > 0.01;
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
  d["wxStream"] = streamUrl.length() > 0 || liveBand();
  d["wxPlaying"] = streaming;
  if (streaming && liveBand()) d["wxKhz"] = wbChannel();
}

}  // namespace wxalerts
