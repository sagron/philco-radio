#include "wxalerts.h"
#include "web.h"
#include "radio.h"

#include "commands.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <time.h>

#include "app_state.h"
#include "config.h"
#include "dial.h"
#include "announce.h"
#include "local_stations.h"
#include "audio_fx.h"
#include "extras.h"
#include "net_task.h"
#include "stream_health.h"
#include "tuner.h"
#include "tuner_logic.h"
#include "settings.h"

using shantyman::Band;
using shantyman::Station;
using shantyman::StationTable;

namespace radio {

static StationTable stations;
static uint32_t lastTuneAt = 0;
static bool settled = true;
static const Station* playing = nullptr;  // station currently sent to the WiiM
static bool staticPlaying = false;
static uint32_t lastPlaySeq = 0;
static uint32_t lastDetentAt = 0;
static uint32_t rev = 0;
static std::string playingKey;
static bool netPending = false;  // Internet source: play state.internetIdx once netAt passes
static uint32_t netAt = 0;  // stream_health key of the station sent to the WiiM
// Stage 2: playing over the air (the receiver into the WiiM's line in) rather than a stream.
static bool onAir = false;
bool overTheAir() { return onAir; }
static bool wantAir() {
  if (!tuner::fitted() || !state.power || state.source != Source::Radio) return false;
  bool bandAir = state.tunerBands >> static_cast<int>(state.band) & 1;
  return shantyman::radioPath(true, bandAir, !state.noInternet) == shantyman::RadioPath::Receiver;
}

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
  if (now < 1700000000) return shantyman::NO_DAY;
  return (int32_t)(now / 86400);  // UTC day number (EiBi days and dates are UTC)
}

const StationTable& table() { return stations; }

// Your own stations first; otherwise the local station on that frequency (from your ZIP code).
static const Station* lookup(uint32_t khz, int m, int32_t day, bool* isLocal = nullptr) {
  const Station* s = stations.find(state.band, khz, m, day);
  if (isLocal) *isLocal = false;
  if (s || !local::enabled() || state.band == Band::SW) return s;
  s = local::table().find(state.band, khz, m, day);
  if (isLocal) *isLocal = s != nullptr;
  return s;
}

// Distance to the nearest station on air on this band, or -1 if none.
static long nearestOnAir() {
  long best = -1;
  int m = utcMinute();
  int32_t d = utcDay();
  const std::vector<Station>* lists[] = {&stations.stations, &local::table().stations};
  for (const auto* list : lists) {
    if (list != &stations.stations && !local::enabled()) continue;
    for (const auto& s : *list) {
      if (s.band != state.band || !s.onAirAt(m, d)) continue;
      long dist = labs((long)s.khz - (long)state.currentKhz());
      if (best < 0 || dist < best) best = dist;
    }
  }
  return best;
}

static void updateStaticLevel() {
  fx::setStaticGain(shantyman::staticGain(nearestOnAir(), shantyman::bandInfo(state.band).snapKhz));
}

static void parseStream(JsonObject o, Station& s) {
  s.name = (const char*)(o["name"] | "");
  s.rbUuid = (const char*)(o["rb"] | "");
  s.rbName = (const char*)(o["rbName"] | "");
  s.url = (const char*)(o["url"] | "");
  s.preset = o["preset"] | 0;
}
static bool hasStream(const Station& s) { return !(s.rbUuid.empty() && s.rbName.empty() && s.url.empty() && s.preset == 0); }

static bool parseStations(JsonDocument& doc, StationTable& out) {
  JsonArray arr = doc["stations"];
  if (arr.isNull()) return false;
  out.stations.clear();
  out.internet.clear();
  for (JsonObject o : doc["internet"].as<JsonArray>()) {
    Station s;
    parseStream(o, s);
    if (hasStream(s) && out.internet.size() < 100) out.internet.push_back(std::move(s));
  }
  for (JsonObject o : arr) {
    Station s;
    if (!shantyman::bandFromName(o["band"] | "", s.band)) continue;
    s.khz = o["khz"] | 0;
    if (s.khz < shantyman::bandInfo(s.band).minKhz || s.khz > shantyman::bandInfo(s.band).maxKhz) continue;
    parseStream(o, s);
    for (JsonObject w : o["windows"].as<JsonArray>()) {
      int a = shantyman::parseHHMM(w["from"] | ""), b = shantyman::parseHHMM(w["to"] | "");
      if (a < 0 || b < 0) continue;
      shantyman::TimeWindow tw((uint16_t)a, (uint16_t)b, shantyman::parseDaySpec(w["days"] | ""));
      if (tw.days.kind == shantyman::DaySpec::Never) continue;
      tw.dateFrom = shantyman::parseIsoDate(w["dateFrom"] | "");
      tw.dateTo = shantyman::parseIsoDate(w["dateTo"] | "");
      s.windows.push_back(tw);
    }
    if (!hasStream(s)) continue;
    out.stations.push_back(std::move(s));
  }
  return true;
}

bool loadStations() {
  JsonDocument doc;
  DeserializationError e = settings::loadJson("/stations.json", doc);
  if (e == DeserializationError::EmptyInput) return false;
  bool ok = !e && parseStations(doc, stations);
  playing = nullptr;  // pointers into the old table are gone
  log_i("Loaded %u stations", (unsigned)stations.stations.size());
  return ok;
}

bool saveStations(const String& json) {
  JsonDocument doc;
  StationTable check;
  if (deserializeJson(doc, json) || !parseStations(doc, check)) return false;
  if (!settings::saveFile("/stations.json", json)) return false;
  bool ok = loadStations();
  rev++;
  touchState(false);
  settled = false;  // re-evaluate the current frequency against the new table
  lastTuneAt = millis();
  return ok;
}

String stationsJson() {
  String s;
  settings::Read r = settings::readText("/stations.json", s);
  return r == settings::Read::Missing ? String("{\"stations\":[]}") : s;  // "" if it couldn't be read
}

void begin() { loadStations(); }

static void play(const Station* s);

static void markTuned(bool dip = true) {
  tuner::stopScan();  // turning the knob ends a scan
  if (onAir) tuner::tune(state.band, state.currentKhz());  // real radio answers the knob at once
  if (playing && dip) fx::dip();             // drifting off the station
  else if (staticPlaying) updateStaticLevel();  // static follows the pointer
  lastTuneAt = millis();
  settled = false;
  state.onStation = false;
  state.localStation = false;
  state.stationName = "";
  dial::moveToKhz(state.band, state.currentKhz());
  touchState();
}

// Seeking (next/previous station) sweeps the pointer there instead of jumping, as a radio's dial
// would: one step every 25 ms, more per tick on a long way so it takes at most 1.5 s. The screens
// glide the number the same way. Any other tuning stops it.
// No static on the way (static plays only when the dial rests where there's no station): the
// station is asked for as the sweep starts, since the amp takes about a second to start anything,
// held quiet like a signal-seeking car radio, and faded in as the pointer arrives.
constexpr uint32_t SEEK_TICK_MS = 25, SEEK_MAX_TICKS = 60;
static uint32_t seekTarget = 0, seekAt = 0, seekStride = 1;
static int seekDir = 0;
static bool seekFadePending = false;  // the station started during the sweep: fade it in on arrival

static void seekFadeIn() {
  if (!seekFadePending) return;
  seekFadePending = false;
  fx::fadeIn(1500);
}
static void stopSeek() {  // other tuning took over
  seekTarget = 0;
  seekFadeIn();  // whatever plays isn't held quiet
}

// How far k is from cur going dir, round the band's ends (the whole band if they're the same).
static uint32_t aheadKhz(uint32_t cur, uint32_t k, int dir) {
  const auto& b = shantyman::bandInfo(state.band);
  uint32_t span = b.maxKhz - b.minKhz + b.stepKhz;
  uint32_t d = dir > 0 ? (k >= cur ? k - cur : k + span - cur) : (k <= cur ? cur - k : cur + span - k);
  return d % span == 0 ? span : d % span;
}

static void seekTick(uint32_t now) {
  if (!seekTarget) return;
  if (state.source != Source::Radio) { seekTarget = 0; return; }
  if (now - seekAt < SEEK_TICK_MS) return;
  seekAt = now;
  const auto& b = shantyman::bandInfo(state.band);
  uint32_t cur = state.currentKhz(), move = seekStride * b.stepKhz;
  if (aheadKhz(cur, seekTarget, seekDir) <= move) {  // there: lock on at once
    state.khz[static_cast<int>(state.band)] = seekTarget;
    seekTarget = 0;
    markTuned(false);
    lastTuneAt = now - TUNE_SETTLE_MS;
    seekFadeIn();  // if the amp is already playing it; else when it starts (handlePlayResult)
    return;
  }
  long k = (long)cur + seekDir * (long)move;
  if (k > (long)b.maxKhz) k = b.minKhz + (k - b.maxKhz - b.stepKhz);  // round the end of the dial
  if (k < (long)b.minKhz) k = b.maxKhz - (b.minKhz - k - b.stepKhz);
  state.khz[static_cast<int>(state.band)] = (uint32_t)k;
  markTuned(false);  // the station ahead is held quiet already
}

void selectBand(Band band) {
  stopSeek();
  if (state.source != Source::Radio || state.band != band) announce::mode(announce::idForBand(static_cast<int>(band)));
  state.source = Source::Radio;
  state.band = band;
  playing = nullptr;
  markTuned();
}

void tuneBy(int detents) {
  stopSeek();
  // Spin faster = bigger steps.
  uint32_t now = millis();
  int mult = (now - lastDetentAt < 60) ? 5 : 1;
  lastDetentAt = now;
  long khz = (long)state.currentKhz() + (long)detents * mult * shantyman::bandInfo(state.band).stepKhz;
  state.khz[static_cast<int>(state.band)] = shantyman::clampToBand(state.band, khz);
  markTuned();
}

void tuneTo(uint32_t khz) {
  stopSeek();
  state.khz[static_cast<int>(state.band)] = shantyman::clampToBand(state.band, khz);
  markTuned();
}

void nextStation(int dir) {
  const Station* s = stations.next(state.band, state.currentKhz(), utcMinute(), dir, utcDay());
  if (local::enabled() && state.band != Band::SW) {  // the nearer of your next station and the next local one
    const Station* l = local::table().next(state.band, state.currentKhz(), utcMinute(), dir, utcDay());
    uint32_t cur = state.currentKhz(), span = shantyman::bandInfo(state.band).maxKhz - shantyman::bandInfo(state.band).minKhz + 1;
    auto ahead = [&](const Station* x) -> uint32_t {
      if (!x) return UINT32_MAX;
      uint32_t d = dir > 0 ? (x->khz > cur ? x->khz - cur : x->khz + span - cur) : (x->khz < cur ? cur - x->khz : cur + span - x->khz);
      return d % span == 0 ? span : d % span;
    };
    if (ahead(l) < ahead(s)) s = l;
  }
  uint32_t target = s ? s->khz : 0;
  // Over the air, the stations the last scan of this band found count too.
  if (onAir && tuner::scanDone() && tuner::scanBand() == state.band) {
    uint32_t cur = state.currentKhz(), span = shantyman::bandInfo(state.band).maxKhz - shantyman::bandInfo(state.band).minKhz + 1;
    auto ahead = [&](uint32_t k) -> uint32_t {
      uint32_t d = dir > 0 ? (k > cur ? k - cur : k + span - cur) : (k < cur ? cur - k : cur + span - k);
      return d % span == 0 ? span : d % span;
    };
    for (const auto& h : tuner::scanFound())
      if (h.khz != cur && (!target || ahead(h.khz) < ahead(target))) target = h.khz;
  }
  if (!target) return;
  uint32_t steps = aheadKhz(state.currentKhz(), target, dir) / shantyman::bandInfo(state.band).stepKhz;
  if (steps <= 1) {
    tuneTo(target);
    lastTuneAt = millis() - TUNE_SETTLE_MS;  // straight there, no settle wait
    return;
  }
  seekTarget = target;  // sweep there (seekTick)
  // Ask for the station now, held quiet until the pointer arrives. Over the air the receiver
  // makes its own static as it sweeps; offline, static plays when it settles.
  if (!onAir && !state.noInternet && s && s->khz == target && s != playing) play(s);
  seekDir = dir > 0 ? 1 : -1;
  seekStride = (steps + SEEK_MAX_TICKS - 1) / SEEK_MAX_TICKS;
  seekAt = millis() - SEEK_TICK_MS;
}

void scan(Band b) { tuner::startScan(b, state.band, state.currentKhz()); }

String stationNameAt(Band b, uint32_t khz) {
  int m = utcMinute();
  int32_t d = utcDay();
  const Station* s = stations.find(b, khz, m, d);
  if (!s && local::enabled() && b != Band::SW) s = local::table().find(b, khz, m, d);
  return s ? String(s->name.c_str()) : String();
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

void removeFavorite(uint32_t khz) {
  auto& favs = state.favorites[static_cast<int>(state.band)];
  for (auto it = favs.begin(); it != favs.end(); ++it)
    if (*it == khz) {
      favs.erase(it);
      touchState();
      return;
    }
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

static String staticUrl() { return web::selfUrl("/static.wav"); }

static void play(const Station* s);
static void handlePlayResult();
static void airUpdate(uint32_t now);

// ---- A genre (from a mood, e.g. Party → dance): a Radio Browser tag search, played on the
// Internet source. Next / previous step through that genre's stations instead of the list.
static Station genre;
static String genreTag;
static bool genreOn = false;
static int genreSkip = 0;
static void pickGenre(bool now) {
  if (playing) fx::dip();
  playing = nullptr;  // the same pretend station, a different stream: play again
  state.stationName = genre.name.c_str();
  state.onStation = true;
  netPending = true;
  netAt = now ? millis() - TUNE_SETTLE_MS : millis();
  touchState();
}

// ---- Internet tab (no dial frequency; the tune knob and station keys step through the list)
static void pickInternet(int idx, bool now) {
  int n = (int)stations.internet.size();
  if (!n) return;
  genreOn = false;
  state.internetIdx = (uint8_t)(((idx % n) + n) % n);
  const Station& s = stations.internet[state.internetIdx];
  if (playing) fx::dip();
  state.stationName = s.name.c_str();
  state.onStation = true;
  netPending = true;
  netAt = now ? millis() - TUNE_SETTLE_MS : millis();
  touchState();
}

void playInternet(int idx) {
  if (stations.internet.empty()) return;
  if (state.source != Source::Internet) {
    state.internetIdx = (uint8_t)idx;
    cmd::selectSource(Source::Internet);  // announces, then resume() starts it
  } else {
    pickInternet(idx, true);
  }
}

void stepInternet(int dir, bool now) {
  if (genreOn) {
    genreSkip = max(0, genreSkip + dir);
    return pickGenre(now);
  }
  pickInternet((int)state.internetIdx + dir, now);
}

void playGenre(const String& tag, const String& label) {
  String t = tag;
  t.trim();
  if (!t.length()) return;
  genreTag = t;
  genre = Station();
  genre.name = (label.length() ? label : t).c_str();
  genreSkip = 0;
  genreOn = true;
  if (state.source != Source::Internet) cmd::selectSource(Source::Internet);  // announces, then resume() starts it
  else pickGenre(true);
}
bool playingGenre() { return genreOn && state.source == Source::Internet; }

static void play(const Station* s) {
  playing = s;
  staticPlaying = false;
  state.streamError = false;
  state.streamFallback = false;
  playingKey = streams::key(*s);
  net::PlayRequest r;
  r.preset = s->preset;
  r.url = s->url.c_str();
  r.lastGood = streams::lastGood(playingKey);
  r.rbUuid = s->rbUuid.c_str();
  r.searchName = (s->rbName.empty() ? s->name : s->rbName).c_str();
  if (s == &genre) {  // a genre: search by tag only, and always fresh (so "another one" changes it)
    r.lastGood = "";
    r.searchName = "";
    r.searchTag = genreTag;
    r.tagSkip = genreSkip;
  }
  fx::muteForStart();  // starts quiet, fades in once the WiiM reports it's playing
  net::play(r);
}

static void playStatic() {
  updateStaticLevel();
  if (staticPlaying) return;
  staticPlaying = true;
  playing = nullptr;
  playingKey.clear();
  net::post(net::JobType::PlayUrl, staticUrl().c_str());
}

void resume() {
  playing = nullptr;
  staticPlaying = false;
  netPending = false;
  if (state.source == Source::Internet) {
    if (genreOn) pickGenre(true);
    else pickInternet(state.internetIdx, true);  // nothing saved: just follow whatever the WiiM plays
    return;
  }
  settled = false;
  lastTuneAt = millis() - TUNE_SETTLE_MS;
}

void update(uint32_t now) {
  seekTick(now);
  // Internet down (WiFi fine): the WiiM can still play the static clip from this radio.
  bool inetDown = !net::internetOk();
  if (inetDown != state.noInternet) {
    state.noInternet = inetDown;
    touchState(false);
    if (!inetDown && state.power && (state.source == Source::Radio || state.source == Source::Internet)) resume();
  }
  tuner::poll(now);  // a band scan runs whether or not the receiver is playing
  {  // the app follows a scan's progress, and hears when it's done
    static bool wasScanning = false;
    static uint32_t lastScanPush = 0;
    bool sc = tuner::scanning();
    if (sc != wasScanning || (sc && now - lastScanPush > 700)) { wasScanning = sc; lastScanPush = now; touchState(false); }
  }
  // Over the air or streams: switch the WiiM's input and the relay when that changes.
  bool air = wantAir();
  if (air != onAir) {
    onAir = air;
    if (air) {
      playing = nullptr;
      staticPlaying = false;
      playingKey.clear();
      tuner::route(true);
      tuner::tune(state.band, state.currentKhz());
      tuner::mute(false);
      net::post(net::JobType::SwitchMode, "line-in");
      settled = false;
      lastTuneAt = now;
    } else {
      tuner::mute(true);
      tuner::route(false);  // the turntable's again
      if (state.power && state.source == Source::Radio) resume();
    }
    touchState(false);
  }
  if (!state.power) return;
  if (state.source == Source::Internet) {
    if (netPending && now - netAt >= TUNE_SETTLE_MS && (genreOn || state.internetIdx < stations.internet.size())) {
      netPending = false;
      const Station* s = genreOn ? &genre : &stations.internet[state.internetIdx];
      if (state.noInternet) playStatic();
      else if (s != playing) play(s);
      touchState();
    }
    handlePlayResult();
    return;
  }
  if (state.source != Source::Radio || !onAir) {
    if (state.npFromRds) state.npFromRds = false, state.rdsPty = "";  // the WiiM's own song info again
  }
  if (state.source != Source::Radio) return;
  if (onAir) return airUpdate(now);

  // The local list was refreshed (or switched off): pointers into it are gone, so look again.
  static uint32_t lastLocalRev = local::revision();
  static bool lastLocalOn = local::enabled();
  if (local::revision() != lastLocalRev || local::enabled() != lastLocalOn) {
    lastLocalRev = local::revision();
    lastLocalOn = local::enabled();
    if (state.localStation || !playing) {
      playing = nullptr;
      settled = false;
      lastTuneAt = now - TUNE_SETTLE_MS;
    }
  }

  if (!settled && now - lastTuneAt >= TUNE_SETTLE_MS) {
    settled = true;
    bool isLocal = false;
    const Station* s = lookup(state.currentKhz(), utcMinute(), utcDay(), &isLocal);
    state.localStation = isLocal;
    if (s) {
      if (state.currentKhz() != s->khz) {  // snap the pointer onto the station
        state.khz[static_cast<int>(state.band)] = s->khz;
        dial::moveToKhz(state.band, s->khz);
      }
      state.onStation = true;
      state.stationName = s->name.c_str();
      if (state.noInternet) playStatic();
      else if (s != playing) play(s);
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
    const Station* s = lookup(state.currentKhz(), m, utcDay());
    if (s != playing && !(s == nullptr && staticPlaying)) {
      settled = false;
      lastTuneAt = now - TUNE_SETTLE_MS;
    }
  }

  handlePlayResult();
}

// Over the air: the name from your station list (or the local list) when the dial settles, else
// the station's own RDS name on FM; "on station" from the real signal.
static void airUpdate(uint32_t now) {
  tuner::poll(now);
  if (wxalerts::streamPlaying()) return;  // the weather band has the receiver
  bool changed = false;
  if (!settled && now - lastTuneAt >= TUNE_SETTLE_MS) {
    settled = true;
    bool isLocal = false;
    const Station* s = lookup(state.currentKhz(), utcMinute(), utcDay(), &isLocal);
    state.localStation = isLocal;
    if (s && state.currentKhz() != s->khz) {  // snap onto the station, as with streams
      state.khz[static_cast<int>(state.band)] = s->khz;
      dial::moveToKhz(state.band, s->khz);
      tuner::tune(state.band, s->khz);
    }
    state.stationName = s ? s->name.c_str() : "";
    changed = true;
  }
  tuner::Signal g = tuner::signal();
  bool on = shantyman::tunerOnStation(state.band, g.rssi, g.snr);
  if (on != state.onStation) { state.onStation = on; changed = true; }
  if (settled && state.stationName.isEmpty() && state.band == Band::FM) {
    String n = tuner::rdsName();
    if (n.length() && n != state.stationName) { state.stationName = n; changed = true; }
  }
  // FM RDS: the song (RadioText, "Artist - Title") and the programme type, for the screens.
  if (state.band == Band::FM) {
    String rt = settled ? tuner::rdsText() : String();
    std::string artist, title;
    bool song = rt.length() && shantyman::splitRadioText(rt.c_str(), artist, title);
    String t = song ? String(title.c_str()) : rt, a = song ? String(artist.c_str()) : String();
    String pt = settled ? String(shantyman::rdsPtyName(tuner::rdsPty(), TUNER_FM_DEEMPHASIS_US != 50)) : String();
    if (!state.npFromRds || t != state.npTitle || a != state.npArtist || pt != state.rdsPty) {
      state.npFromRds = true;
      state.npTitle = t;
      state.npArtist = a;
      state.npAlbum = "";
      state.npArt = "";
      state.nowPlaying = a.length() ? a + " — " + t : t;
      state.rdsPty = pt;
      changed = true;
    }
  } else if (state.npFromRds) {
    state.npFromRds = false;
    state.rdsPty = "";
    changed = true;
  }
  static uint32_t lastSig = 0;
  if (changed || now - lastSig > 2000) {  // signal bars for the app, now and then
    lastSig = now;
    touchState(false);
  }
}

static void handlePlayResult() {
  net::PlayResult r = net::lastPlay();
  if (r.seq != lastPlaySeq) {
    lastPlaySeq = r.seq;
    if (playing && r.ok) {
      if (seekTarget) seekFadePending = true;  // still sweeping: fade in when the pointer arrives
      else fx::fadeIn(1500);
      if (playing == &genre && r.name[0]) {  // "Dance · <the station that played>"
        state.stationName = String(genre.name.c_str()) + " · " + r.name;
        touchState();
      }
      state.streamFallback = r.fallback;
      streams::markResult(playingKey, true, r.url);
    } else if (playing) {
      // Only blame the station if the internet is up (the check runs right after a failure).
      if (net::internetOk()) streams::markResult(playingKey, false, "");
      state.streamError = true;
      playStatic();  // dead stream: static, and the app shows the error
    }
    touchState(false);
  }
}

}  // namespace radio
