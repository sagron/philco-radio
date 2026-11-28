#include "radio.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <time.h>

#include "app_state.h"
#include "config.h"
#include "dial.h"
#include "net_task.h"

using philco::Band;
using philco::Station;
using philco::StationTable;

namespace radio {

static StationTable stations;
static uint32_t lastTuneAt = 0;
static bool settled = true;
static const Station* playing = nullptr;  // station currently sent to the WiiM
static bool staticPlaying = false;
static uint32_t lastPlaySeq = 0;
static uint32_t lastDetentAt = 0;
static uint32_t rev = 0;

uint32_t revision() { return rev; }

int utcMinute() {
  time_t now = time(nullptr);
  if (now < 1700000000) return -1;  // clock not set yet
  struct tm t;
  gmtime_r(&now, &t);
  return t.tm_hour * 60 + t.tm_min;
}

int32_t utcDay() {
  time_t now = time(nullptr);
  if (now < 1700000000) return philco::NO_DAY;
  return (int32_t)(now / 86400);  // UTC day number (EiBi days and dates are UTC)
}

const StationTable& table() { return stations; }

static bool parseStations(JsonDocument& doc, StationTable& out) {
  JsonArray arr = doc["stations"];
  if (arr.isNull()) return false;
  out.stations.clear();
  for (JsonObject o : arr) {
    Station s;
    if (!philco::bandFromName(o["band"] | "", s.band)) continue;
    s.khz = o["khz"] | 0;
    if (s.khz < philco::bandInfo(s.band).minKhz || s.khz > philco::bandInfo(s.band).maxKhz) continue;
    s.name = (const char*)(o["name"] | "");
    s.rbUuid = (const char*)(o["rb"] | "");
    s.rbName = (const char*)(o["rbName"] | "");
    s.url = (const char*)(o["url"] | "");
    s.preset = o["preset"] | 0;
    for (JsonObject w : o["windows"].as<JsonArray>()) {
      int a = philco::parseHHMM(w["from"] | ""), b = philco::parseHHMM(w["to"] | "");
      if (a < 0 || b < 0) continue;
      philco::TimeWindow tw((uint16_t)a, (uint16_t)b, philco::parseDaySpec(w["days"] | ""));
      if (tw.days.kind == philco::DaySpec::Never) continue;
      tw.dateFrom = philco::parseIsoDate(w["dateFrom"] | "");
      tw.dateTo = philco::parseIsoDate(w["dateTo"] | "");
      s.windows.push_back(tw);
    }
    if (s.rbUuid.empty() && s.rbName.empty() && s.url.empty() && s.preset == 0) continue;
    out.stations.push_back(std::move(s));
  }
  return true;
}

bool loadStations() {
  File f = LittleFS.open("/stations.json", "r");
  if (!f) return false;
  JsonDocument doc;
  bool ok = !deserializeJson(doc, f) && parseStations(doc, stations);
  f.close();
  playing = nullptr;  // pointers into the old table are gone
  log_i("Loaded %u stations", (unsigned)stations.stations.size());
  return ok;
}

bool saveStations(const String& json) {
  JsonDocument doc;
  StationTable check;
  if (deserializeJson(doc, json) || !parseStations(doc, check)) return false;
  File f = LittleFS.open("/stations.json", "w");
  if (!f) return false;
  f.print(json);
  f.close();
  bool ok = loadStations();
  rev++;
  touchState(false);
  settled = false;  // re-evaluate the current frequency against the new table
  lastTuneAt = millis();
  return ok;
}

String stationsJson() {
  File f = LittleFS.open("/stations.json", "r");
  if (!f) return "{\"stations\":[]}";
  String s = f.readString();
  f.close();
  return s;
}

void begin() { loadStations(); }

static void markTuned() {
  lastTuneAt = millis();
  settled = false;
  state.onStation = false;
  state.stationName = "";
  dial::moveToKhz(state.band, state.currentKhz());
  touchState();
}

void selectBand(Band band) {
  state.source = Source::Radio;
  state.band = band;
  playing = nullptr;
  markTuned();
}

void tuneBy(int detents) {
  // Spin faster = bigger steps.
  uint32_t now = millis();
  int mult = (now - lastDetentAt < 60) ? 5 : 1;
  lastDetentAt = now;
  long khz = (long)state.currentKhz() + (long)detents * mult * philco::bandInfo(state.band).stepKhz;
  state.khz[static_cast<int>(state.band)] = philco::clampToBand(state.band, khz);
  markTuned();
}

void tuneTo(uint32_t khz) {
  state.khz[static_cast<int>(state.band)] = philco::clampToBand(state.band, khz);
  markTuned();
}

void nextStation(int dir) {
  const Station* s = stations.next(state.band, state.currentKhz(), utcMinute(), dir, utcDay());
  if (!s) return;
  tuneTo(s->khz);
  lastTuneAt = millis() - TUNE_SETTLE_MS;  // jump straight there, no settle wait
}

void toggleFavorite() {
  auto& favs = state.favorites[static_cast<int>(state.band)];
  uint32_t f = state.currentKhz();
  for (auto it = favs.begin(); it != favs.end(); ++it)
    if (*it == f) {
      favs.erase(it);
      touchState();
      return;
    }
  if (favs.size() >= 8) favs.erase(favs.begin());
  favs.push_back(f);
  state.profilePulseAt = millis();  // reuse the confirmation flash
  touchState();
}

void nextFavorite() {
  auto& favs = state.favorites[static_cast<int>(state.band)];
  if (favs.empty()) {
    nextStation(+1);
    return;
  }
  uint32_t cur = state.currentKhz();
  size_t i = 0;
  for (; i < favs.size(); i++)
    if (favs[i] == cur) break;
  uint32_t nextF = favs[(i + 1) % favs.size()];
  tuneTo(nextF);
  lastTuneAt = millis() - TUNE_SETTLE_MS;
}

static String staticUrl() { return "http://" + WiFi.localIP().toString() + "/static.wav"; }

static void play(const Station* s) {
  playing = s;
  staticPlaying = false;
  state.streamError = false;
  // "name:<text>" asks the network task to search Radio Browser instead of using a UUID.
  std::string key = !s->rbUuid.empty() ? s->rbUuid : (s->rbName.empty() ? "" : "name:" + s->rbName);
  net::post(net::JobType::PlayStation, key.c_str(), s->preset, s->url.c_str());
}

static void playStatic() {
  if (staticPlaying) return;
  staticPlaying = true;
  playing = nullptr;
  net::post(net::JobType::PlayUrl, staticUrl().c_str());
}

void resume() {
  playing = nullptr;
  staticPlaying = false;
  settled = false;
  lastTuneAt = millis() - TUNE_SETTLE_MS;
}

void update(uint32_t now) {
  if (!state.power || state.source != Source::Radio) return;

  if (!settled && now - lastTuneAt >= TUNE_SETTLE_MS) {
    settled = true;
    const Station* s = stations.find(state.band, state.currentKhz(), utcMinute(), utcDay());
    if (s) {
      if (state.currentKhz() != s->khz) {  // snap the pointer onto the station
        state.khz[static_cast<int>(state.band)] = s->khz;
        dial::moveToKhz(state.band, s->khz);
      }
      state.onStation = true;
      state.stationName = s->name.c_str();
      if (s != playing) play(s);
    } else {
      playStatic();
    }
    touchState();
  }

  // SW schedules change on the hour: re-check once a minute while parked on a station.
  static int lastMinute = -1;
  int m = utcMinute();
  if (settled && m >= 0 && m != lastMinute) {
    lastMinute = m;
    const Station* s = stations.find(state.band, state.currentKhz(), m, utcDay());
    if (s != playing && !(s == nullptr && staticPlaying)) {
      settled = false;
      lastTuneAt = now - TUNE_SETTLE_MS;
    }
  }

  net::PlayResult r = net::lastPlay();
  if (r.seq != lastPlaySeq) {
    lastPlaySeq = r.seq;
    if (!r.ok) {
      state.streamError = true;
      playStatic();  // dead stream: static, and the app shows the error
    }
    touchState(false);
  }
}

}  // namespace radio
