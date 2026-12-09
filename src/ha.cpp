#include "ha.h"

#include <PubSubClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include <functional>

#include "app_state.h"
#include "bands.h"
#include "config.h"
#include "fw_update.h"
#include "link_proto.h"
#include "moods.h"
#include "web.h"
#include "netlink.h"
#include "mem.h"

namespace ha {

struct Cfg {
  bool on = false, tls = false;
  String host, user, pass, prefix = "homeassistant";
  uint16_t port = 1883;
};
static Cfg cfg;
static WiFiClient plain;
static WiFiClientSecure secureClient;
static PubSubClient mqtt;
static String devId, base, lastError;
static bool announced = false;
static uint32_t lastTry = 0;
static SemaphoreHandle_t mu;  // guards cfg, latest and moodList between the main loop and the task
static void task(void*);

// What Home Assistant shows as sources, and the radio's own names for them.
static const char* const LABELS[] = {"AM", "FM", "Shortwave", "Phono", "Bluetooth", "USB", "Network", "Internet radio", "TV"};
static const char* const NAMES[] = {"AM", "FM", "SW", "PHONO", "BT", "USB", "NET", "INTERNET", "TV"};
static const int NSRC = 9;
// Only what this radio has, like the app and Alexa/Google: no Phono without a turntable, no TV
// without a TV input. (A USB drive or media server that comes and goes stays listed: picking USB
// makes the radio look for the drive again.)
static bool offered(int i) {
  if (!strcmp(NAMES[i], "PHONO")) return state.hasPhono;
  if (!strcmp(NAMES[i], "TV")) return state.tvInput != 0;
  return true;
}
static uint16_t offeredMask() {
  uint16_t m = 0;
  for (int i = 0; i < NSRC; i++) m |= offered(i) ? 1u << i : 0;
  return m;
}
static uint16_t announcedMask = 0;

// Moods everyone can see (the radio's and shared ones), as "id\tname" lines: copied by the main
// loop, offered as a select, and re-announced when one is added, renamed or removed.
static String moodList, announcedMoods;
static const char* const NO_MOOD = "None";
static void eachMood(const String& list, std::function<void(const String& id, const String& name)> fn) {
  int at = 0;
  while (at < (int)list.length()) {
    int nl = list.indexOf('\n', at);
    if (nl < 0) nl = list.length();
    int tab = list.indexOf('\t', at);
    if (tab > at && tab < nl) fn(list.substring(at, tab), list.substring(tab + 1, nl));
    at = nl + 1;
  }
}

static String currentLabel() {
  if (state.source == Source::Radio) {
    const char* b = shantyman::bandInfo(state.band).name;
    for (int i = 0; i < 3; i++)
      if (!strcmp(NAMES[i], b)) return LABELS[i];
  }
  const char* n = sourceName(state.source);
  for (int i = 3; i < NSRC; i++)
    if (!strcmp(NAMES[i], n)) return LABELS[i];
  return n;
}

static void load() {
  Preferences p;
  p.begin("ha", true);
  cfg.on = p.getBool("on", false);
  cfg.tls = p.getBool("tls", false);
  cfg.host = p.getString("host", "");
  cfg.port = p.getUShort("port", 1883);
  cfg.user = p.getString("user", "");
  cfg.pass = p.getString("pass", "");
  cfg.prefix = p.getString("prefix", "homeassistant");
  p.end();
}
static void save() {
  Preferences p;
  p.begin("ha", false);
  p.putBool("on", cfg.on);
  p.putBool("tls", cfg.tls);
  p.putString("host", cfg.host);
  p.putUShort("port", cfg.port);
  p.putString("user", cfg.user);
  p.putString("pass", cfg.pass);
  p.putString("prefix", cfg.prefix);
  p.end();
}

static void sendCommand(const char* json) { web::enqueueCommand(json, (uint8_t)shantyman::Role::Admin); }

static void onMessage(char* topic, byte* payload, unsigned int len) {
  String t = topic, v;
  if (len > 64) return;  // ON/OFF, PRESS, a number, a source or a mood name
  v.concat((const char*)payload, len);  // the payload isn't NUL-terminated
  v.trim();
  JsonDocument d;
  if (t == base + "/power/set") {
    d["cmd"] = "power";
    d["on"] = v == "ON";
  } else if (t == base + "/mute/set") {
    d["cmd"] = "mute";
    d["on"] = v == "ON";
  } else if (t == base + "/volume/set") {
    d["cmd"] = "volume";
    d["value"] = constrain(v.toInt(), 0, 100);
  } else if (t == base + "/source/set") {
    for (int i = 0; i < NSRC; i++)
      if (v == LABELS[i] && offered(i)) {
        d["cmd"] = "source";
        d["name"] = NAMES[i];
      }
    if (!d["cmd"].is<const char*>()) return;
  } else if (t == base + "/playpause/set") {
    d["cmd"] = "playPause";
  } else if (t == base + "/next/set" || t == base + "/previous/set") {
    // On the dial, the next or previous station; elsewhere the next or previous track (or, on
    // internet radio, station). A record has neither, and the radio ignores it.
    d["cmd"] = state.source == Source::Radio ? "next" : "track";
    d["dir"] = t == base + "/next/set" ? 1 : -1;
  } else if (t == base + "/mood/set") {
    if (v == NO_MOOD) {  // choosing None ends the mood
      d["cmd"] = "endMood";
      String js;
      serializeJson(d, js);
      sendCommand(js.c_str());
      return;
    }
    String id;
    xSemaphoreTake(mu, portMAX_DELAY);
    eachMood(moodList, [&](const String& i, const String& n) { if (n == v && !id.length()) id = i; });
    xSemaphoreGive(mu);
    if (!id.length()) return;
    d["cmd"] = "mood";
    d["id"] = id;
  } else return;
  String js;
  serializeJson(d, js);
  sendCommand(js.c_str());
}

static void announce(const String& prefix) {
  auto dev = [](JsonObject o) {
    JsonObject dv = o["dev"].to<JsonObject>();
    dv["ids"][0] = devId;
    dv["name"] = "Shantyman Radio";
    dv["mf"] = "Shantyman";
    dv["mdl"] = "46-1209";
    dv["sw"] = FW_VERSION;
    o["avty_t"] = base + "/availability";
  };
  auto pub = [&](const char* comp, const char* key, std::function<void(JsonObject)> fill) {
    JsonDocument d;
    JsonObject o = d.to<JsonObject>();
    o["uniq_id"] = devId + "_" + key;
    o["obj_id"] = String("shantyman_") + key;
    fill(o);
    dev(o);
    String js;
    serializeJson(d, js);
    mqtt.publish((prefix + "/" + comp + "/" + devId + "_" + key + "/config").c_str(), js.c_str(), true);
  };
  pub("switch", "power", [](JsonObject o) {
    o["name"] = "Power";
    o["stat_t"] = base + "/power";
    o["cmd_t"] = base + "/power/set";
    o["icon"] = "mdi:radio";
  });
  pub("number", "volume", [](JsonObject o) {
    o["name"] = "Volume";
    o["stat_t"] = base + "/volume";
    o["cmd_t"] = base + "/volume/set";
    o["min"] = 0;
    o["max"] = 100;
    o["mode"] = "slider";
    o["icon"] = "mdi:volume-high";
  });
  pub("switch", "mute", [](JsonObject o) {
    o["name"] = "Mute";
    o["stat_t"] = base + "/mute";
    o["cmd_t"] = base + "/mute/set";
    o["icon"] = "mdi:volume-off";
  });
  pub("select", "source", [](JsonObject o) {
    o["name"] = "Source";
    o["stat_t"] = base + "/source";
    o["cmd_t"] = base + "/source/set";
    for (int i = 0; i < NSRC; i++)
      if (offered(i)) o["options"].add(LABELS[i]);
    o["icon"] = "mdi:import";
  });
  auto button = [&](const char* key, const char* name, const char* icon) {
    pub("button", key, [&](JsonObject o) {
      o["name"] = name;
      o["cmd_t"] = base + "/" + key + "/set";
      o["icon"] = icon;
    });
  };
  button("playpause", "Play/pause", "mdi:play-pause");
  button("next", "Next", "mdi:skip-next");
  button("previous", "Previous", "mdi:skip-previous");
  xSemaphoreTake(mu, portMAX_DELAY);
  String moodsNow = moodList;
  xSemaphoreGive(mu);
  pub("select", "mood", [&](JsonObject o) {
    o["name"] = "Mood";
    o["stat_t"] = base + "/mood";
    o["cmd_t"] = base + "/mood/set";
    o["options"].add(NO_MOOD);
    eachMood(moodsNow, [&](const String&, const String& n) { o["options"].add(n); });
    o["icon"] = "mdi:palette";
  });
  announcedMoods = moodsNow;
  pub("sensor", "station", [](JsonObject o) {
    o["name"] = "Station";
    o["stat_t"] = base + "/station";
    o["icon"] = "mdi:radio-tower";
  });
  pub("sensor", "playing", [](JsonObject o) {
    o["name"] = "Now playing";
    o["stat_t"] = base + "/playing";
    o["icon"] = "mdi:music";
  });
  mqtt.subscribe((base + "/+/set").c_str());
  mqtt.publish((base + "/availability").c_str(), "online", true);
  announced = true;
}

struct Snap {
  bool power = false, muted = false;
  int volume = -1;
  String source, station, playing, mood;
  bool operator==(const Snap& o) const {
    return power == o.power && muted == o.muted && volume == o.volume && source == o.source && station == o.station && playing == o.playing &&
           mood == o.mood;
  }
};
static Snap sent, latest;  // latest: copied from the radio's state by the main loop
static bool forceSend = true;

static void publishState() {
  Snap s;
  xSemaphoreTake(mu, portMAX_DELAY);
  s = latest;
  xSemaphoreGive(mu);
  if (s.volume < 0) return;
  if (!forceSend && s == sent) return;
  forceSend = false;
  sent = s;
  mqtt.publish((base + "/power").c_str(), s.power ? "ON" : "OFF", true);
  mqtt.publish((base + "/mute").c_str(), s.muted ? "ON" : "OFF", true);
  mqtt.publish((base + "/volume").c_str(), String(s.volume).c_str(), true);
  mqtt.publish((base + "/source").c_str(), s.source.c_str(), true);
  mqtt.publish((base + "/station").c_str(), s.station.c_str(), true);
  mqtt.publish((base + "/playing").c_str(), s.playing.substring(0, 250).c_str(), true);
  mqtt.publish((base + "/mood").c_str(), s.mood.c_str(), true);
}

void begin() {
  load();
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char id[20];
  snprintf(id, sizeof id, "shantyman_%02x%02x%02x", mac[3], mac[4], mac[5]);
  devId = id;
  base = String("shantyman/") + id;
  mqtt.setBufferSize(2048);  // the mood select lists every shared mood
  mqtt.setCallback(onMessage);
  secureClient.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  mu = xSemaphoreCreateMutex();
  mem::mustStart(mu, "Home Assistant (lock)");
  mem::mustStart(xTaskCreate(task, "ha", 8192, nullptr, 1, nullptr) == pdPASS, "Home Assistant (task)");
}

// The network side runs in its own task, so a slow or missing broker never holds up the radio.
static volatile bool reconnect = false;
static volatile bool online = false;  // set by the task; the app never touches the MQTT client
static void setError(const String& e) {
  xSemaphoreTake(mu, portMAX_DELAY);
  lastError = e;
  xSemaphoreGive(mu);
}
static void work(uint32_t now) {
  online = mqtt.connected();
  Cfg c;
  xSemaphoreTake(mu, portMAX_DELAY);
  c = cfg;
  xSemaphoreGive(mu);
  if (reconnect) {
    reconnect = false;
    if (mqtt.connected()) {
      mqtt.publish((base + "/availability").c_str(), "offline", true);
      mqtt.disconnect();
    }
    lastTry = 0;
  }
  if (!c.on || !c.host.length() || !netlink::up()) {
    if (mqtt.connected()) mqtt.disconnect();
    return;
  }
  if (!mqtt.connected()) {
    announced = false;
    if (lastTry && now - lastTry < 15000) return;
    lastTry = now ? now : 1;
    mqtt.setClient(c.tls ? (Client&)secureClient : (Client&)plain);
    static String host;
    host = c.host;  // PubSubClient keeps the pointer
    mqtt.setServer(host.c_str(), c.port);
    String will = base + "/availability";
    bool ok = c.user.length() ? mqtt.connect(devId.c_str(), c.user.c_str(), c.pass.c_str(), will.c_str(), 0, true, "offline")
                              : mqtt.connect(devId.c_str(), will.c_str(), 0, true, "offline");
    if (!ok) {
      setError("Can't connect to " + c.host + ":" + String(c.port) + " (MQTT state " + String(mqtt.state()) + ")");
      touchState(false);
      return;
    }
    setError("");
    online = true;
    forceSend = true;
    touchState(false);
  }
  if (announced && announcedMask != offeredMask()) announced = false;  // a turntable or TV input set or unset
  if (announced) {
    xSemaphoreTake(mu, portMAX_DELAY);
    bool moodsChanged = moodList != announcedMoods;
    xSemaphoreGive(mu);
    if (moodsChanged) announced = false;  // a mood added, renamed or removed
  }
  if (!announced) {
    announcedMask = offeredMask();
    announce(c.prefix);
  }
  mqtt.loop();
  static uint32_t lastPub = 0;
  if (now - lastPub >= 500) {
    lastPub = now;
    publishState();
  }
}

static void task(void*) {
  for (;;) {
    work(millis());
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void loop(uint32_t now) {  // main loop: copy what Home Assistant shows
  static uint32_t last = 0;
  if (!cfg.on || now - last < 400) return;
  last = now;
  Snap s;
  s.power = state.power;
  s.muted = state.muted;
  s.volume = state.volume;
  s.source = currentLabel();
  s.station = state.castFrom.length() ? state.castFrom : state.stationName;
  s.playing = state.nowPlaying;
  // Moods everyone can see, and the one on now (a profile's private mood shows as None).
  JsonDocument md;
  moods::forVoice(md["all"].to<JsonArray>(), md["mine"].to<JsonObject>());
  String list, cur = moods::currentId();
  s.mood = NO_MOOD;
  for (JsonObject m : md["all"].as<JsonArray>()) {
    String id = m["id"] | "", n = m["name"] | "";
    if (!id.length() || !n.length() || n == NO_MOOD) continue;
    list += id + "\t" + n + "\n";
    if (id == cur) s.mood = n;
  }
  xSemaphoreTake(mu, portMAX_DELAY);
  moodList = list;
  latest = s;
  xSemaphoreGive(mu);
}

void configure(JsonVariantConst d) {
  xSemaphoreTake(mu, portMAX_DELAY);
  if (d["host"].is<const char*>()) {
    cfg.host = d["host"].as<const char*>();
    cfg.host.trim();
  }
  if (d["port"].is<int>()) cfg.port = constrain((int)d["port"], 1, 65535);
  if (d["user"].is<const char*>()) cfg.user = d["user"].as<const char*>();
  if (d["pass"].is<const char*>() && strlen(d["pass"].as<const char*>())) cfg.pass = d["pass"].as<const char*>();
  if (d["tls"].is<bool>()) cfg.tls = d["tls"];
  if (d["prefix"].is<const char*>() && strlen(d["prefix"].as<const char*>())) cfg.prefix = d["prefix"].as<const char*>();
  if (d["on"].is<bool>()) cfg.on = d["on"];
  save();
  lastError = "";
  xSemaphoreGive(mu);
  reconnect = true;
  touchState(false);
}

void addStatus(JsonObject o) {
  xSemaphoreTake(mu, portMAX_DELAY);
  o["on"] = cfg.on;
  o["host"] = cfg.host;
  o["port"] = cfg.port;
  o["user"] = cfg.user;
  o["passSet"] = cfg.pass.length() > 0;
  o["tls"] = cfg.tls;
  o["prefix"] = cfg.prefix;
  o["error"] = lastError;
  xSemaphoreGive(mu);
  o["connected"] = (bool)online;
  o["device"] = devId;
}

}  // namespace ha
