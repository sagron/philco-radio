#include "cloud.h"

#include <PubSubClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>
#include <mbedtls/sha256.h>
#include <time.h>

#include "app_state.h"
#include "bands.h"
#include "config.h"
#include "fw_update.h"
#include "light_color.h"
#include "light_fx.h"
#include "light_scenes.h"
#include "lights.h"
#include "link_proto.h"
#include "radio.h"
#include "voice_logic.h"
#include "web.h"

namespace cloud {

struct Cfg {
  bool on = false;
  String name = "Shantyman", endpoint, thing = "shantyman-radio", cert, key;
};
static Cfg cfg;
// Each assistant's account link: a number the Lambda function checks every token against
// (reported in the shadow as "links"; Disconnect raises it), and when it was linked / last used
// (the Lambda function tells us). 0 = Alexa, 1 = Google.
struct Link {
  uint32_t gen = 1, linkedAt = 0, usedAt = 0;
};
static Link links[2];
static const char* const LINK_IDS[2] = {"alexa", "google"};
static const char* const LINK_NAMES[2] = {"Alexa", "Google"};
// Link code: linking an assistant also needs a code an admin gets here (see cloud/lambda/pair.mjs).
// Only its SHA-256 goes in the shadow; it lasts 10 minutes and is cleared once an assistant links.
static String pairCode, pairHash;  // under mu
static uint32_t pairExp = 0;       // unix time; 0 = no code
static const uint32_t PAIR_SECS = 600;
static void clearPair() { pairCode = pairHash = "", pairExp = 0; }  // caller holds mu
static int linkIndex(const char* who) { return !strcmp(who, "alexa") ? 0 : !strcmp(who, "google") ? 1 : -1; }
static SemaphoreHandle_t mu;
static WiFiClientSecure tls;
static PubSubClient mqtt;
static String lastError, cmdTopic, shadowTopic;  // lastError: under mu (the app reads it from another task)
static volatile bool online = false;            // set by the cloud task; the app never touches the MQTT client
static volatile bool reconnect = false;
static uint32_t lastTry = 0;
static String latest, sent;  // shadow "reported" JSON: built by the main loop, sent by the task
static uint32_t lastSent = 0;

bool allowed(const char* c) { return shantyman::voiceCommandAllowed(c); }
String voiceName() {
  xSemaphoreTake(mu, portMAX_DELAY);
  String n = cfg.name;
  xSemaphoreGive(mu);
  return n;
}

static void load() {
  Preferences p;
  p.begin("cloud", true);
  cfg.on = p.getBool("on", false);
  cfg.name = p.getString("name", "Shantyman");
  cfg.endpoint = p.getString("endpoint", "");
  cfg.thing = p.getString("thing", "shantyman-radio");
  cfg.cert = p.getString("cert", "");
  cfg.key = p.getString("key", "");
  for (int i = 0; i < 2; i++) {
    links[i].gen = p.getULong(i ? "genG" : "genA", 1);
    links[i].linkedAt = p.getULong(i ? "linkG" : "linkA", 0);
  }
  p.end();
}
static void saveLinks() {  // caller holds mu
  Preferences p;
  p.begin("cloud", false);
  for (int i = 0; i < 2; i++) {
    p.putULong(i ? "genG" : "genA", links[i].gen);
    p.putULong(i ? "linkG" : "linkA", links[i].linkedAt);
  }
  p.end();
}
static void save() {
  Preferences p;
  p.begin("cloud", false);
  p.putBool("on", cfg.on);
  p.putString("name", cfg.name);
  p.putString("endpoint", cfg.endpoint);
  p.putString("thing", cfg.thing);
  p.putString("cert", cfg.cert);
  p.putString("key", cfg.key);
  p.end();
}

// A command (or {"cmds":[…]}) from the Lambda function; each one checked, then queued like a
// member's command from the app.
static void onMessage(char* topic, byte* payload, unsigned int len) {
  JsonDocument d;
  if (deserializeJson(d, payload, len)) return;
  auto run = [](JsonVariantConst c) {
    const char* name = c["cmd"] | "";
    if (!strcmp(name, "voiceLinked")) {  // a notice from the Lambda function, not a command
      int i = linkIndex(c["who"] | "");
      uint32_t t = c["t"] | 0;
      if (i < 0 || !t) return;
      xSemaphoreTake(mu, portMAX_DELAY);
      if (c["linked"] | false) {
        links[i].linkedAt = t;
        saveLinks();
        clearPair();  // spent
      } else if (!links[i].linkedAt) {
        links[i].linkedAt = t;  // in use, linked before we kept dates
        saveLinks();
      }
      links[i].usedAt = t;
      xSemaphoreGive(mu);
      touchState(false);
      return;
    }
    if (!allowed(name)) {
      log_w("cloud: refused command '%s'", name);
      return;
    }
    String js;
    serializeJson(c, js);
    web::enqueueCommand(js.c_str(), (uint8_t)shantyman::Role::Member);
  };
  if (d["cmds"].is<JsonArrayConst>())
    for (JsonVariantConst c : d["cmds"].as<JsonArrayConst>()) run(c);
  else run(d.as<JsonVariantConst>());
}

static void setError(const String& e) {
  xSemaphoreTake(mu, portMAX_DELAY);
  lastError = e;
  xSemaphoreGive(mu);
}

static void work(uint32_t now) {
  Cfg c;
  xSemaphoreTake(mu, portMAX_DELAY);
  c = cfg;
  xSemaphoreGive(mu);
  if (reconnect) {
    reconnect = false;
    if (mqtt.connected()) mqtt.disconnect();
    lastTry = 0;
    sent = "";
  }
  if (!c.on || !c.endpoint.length() || !c.cert.length() || !c.key.length() || WiFi.status() != WL_CONNECTED) {
    if (mqtt.connected()) mqtt.disconnect();
    online = false;
    return;
  }
  if (!mqtt.connected()) {
    if (lastTry && now - lastTry < 30000) return;
    lastTry = now ? now : 1;
    static String certBuf, keyBuf, host, clientId;  // the TLS client keeps pointers
    certBuf = c.cert;
    keyBuf = c.key;
    host = c.endpoint;
    clientId = c.thing;
    tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());  // Amazon's roots are in it
    tls.setCertificate(certBuf.c_str());
    tls.setPrivateKey(keyBuf.c_str());
    mqtt.setClient(tls);
    mqtt.setServer(host.c_str(), 8883);
    cmdTopic = "shantyman/" + c.thing + "/cmd";
    shadowTopic = "$aws/things/" + c.thing + "/shadow/update";
    if (!mqtt.connect(clientId.c_str())) {
      setError("Can't connect to AWS IoT (" + c.endpoint + ", MQTT state " + String(mqtt.state()) +
               "). Check the endpoint, the certificate and that the policy is attached.");
      online = false;
      touchState(false);
      return;
    }
    mqtt.subscribe(cmdTopic.c_str(), 1);
    setError("");
    sent = "";
    touchState(false);
    log_i("cloud: connected to %s as %s", c.endpoint.c_str(), c.thing.c_str());
  }
  mqtt.loop();
  if (online != mqtt.connected()) { online = mqtt.connected(); touchState(false); }
  // Report the state when it changes (at most every 2 s), and at least every 5 minutes so
  // the assistants can tell the radio is online.
  String now_;
  xSemaphoreTake(mu, portMAX_DELAY);
  now_ = latest;
  xSemaphoreGive(mu);
  if (now_.length() && ((now_ != sent && now - lastSent > 2000) || now - lastSent > 300000)) {
    String doc = "{\"state\":{\"reported\":" + now_ + "}}";
    if (mqtt.publish(shadowTopic.c_str(), doc.c_str())) {
      sent = now_;
      lastSent = now;
    }
  }
}

static void task(void*) {
  for (;;) {
    work(millis());
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

static const char* sourceCode() {
  if (state.source == Source::Radio) return shantyman::bandInfo(state.band).name;  // AM / FM / SW
  return sourceName(state.source);                                              // PHONO, BT, …
}

void loop(uint32_t now) {
  static uint32_t last = 0;
  if (!cfg.on || now - last < 1000) return;
  last = now;
  JsonDocument d;
  d["name"] = cfg.name;
  d["power"] = state.power;
  d["volume"] = state.volume;
  d["muted"] = state.muted;
  d["src"] = sourceCode();
  d["khz"] = state.currentKhz();
  d["station"] = state.stationName;
  d["playing"] = state.npPlaying;
  d["nowPlaying"] = state.nowPlaying.substring(0, 120);
  d["profile"] = state.profile;
  JsonArray pr = d["profiles"].to<JsonArray>();
  for (auto& p : profiles) pr.add(p.name);
  d["treble"] = state.treble;
  d["bass"] = state.bass;
  d["subOn"] = state.subOn;
  d["sleepMin"] = state.sleepAt ? (int)(((int32_t)(state.sleepAt - millis()) + 59999) / 60000) : 0;
  d["lights"] = (state.brightness * 100 + 127) / 255;
  {  // all the lights: dial color and effect for what's showing now, the drawer light, the back-wall and floor glows, scenes
    int m = lights::colorMode();
    d["dialHex"] = shantyman::rgbwToHex(state.ledColor[m < 6 ? m : 0][0]).c_str();
    d["fx"] = shantyman::lightFxName((shantyman::LightFx)state.ledFx[m < 6 ? m : 0]);
    d["drawerOn"] = state.drawerLight;
    d["drawerPct"] = (state.drawerBright * 100 + 127) / 255;
    d["drawerHex"] = shantyman::rgbwToHex(state.ledColor[m][1]).c_str();
    for (int a = 0; a < AMB_COUNT; a++) {  // backN/On/Pct/Hex, floorN/...; N 0: not fitted, not offered by voice
      const AmbientLight& L = state.amb[a];
      String p = ambName(a);
      d[p + "N"] = state.ambLeds(a);
      d[p + "On"] = L.on;
      d[p + "Pct"] = (L.bright * 100 + 127) / 255;
      d[p + "Hex"] = shantyman::rgbwToHex(L.color).c_str();
    }
    JsonArray sc = d["scenes"].to<JsonArray>();
    for (int i = 0; i < scenes::count(); i++) sc.add(scenes::name(i));
    d["scene"] = scenes::current();
  }
  // Stations Alexa and Google can tune by name or number: favorites first, then the rest of
  // the named stations, then internet radio (kept short: the shadow is limited to 8 KB).
  JsonArray st = d["stations"].to<JsonArray>();
  const auto& tab = radio::table();
  int n = 0;
  for (int b = 0; b < shantyman::BAND_COUNT && n < 40; b++)
    for (uint32_t khz : state.favorites[b]) {
      const shantyman::Station* s = tab.find((shantyman::Band)b, khz, -1);
      JsonObject o = st.add<JsonObject>();
      o["n"] = s ? s->name.c_str() : "";
      o["b"] = shantyman::bandInfo((shantyman::Band)b).name;
      o["k"] = khz;
      o["f"] = 1;
      if (++n >= 40) break;
    }
  for (auto& s : tab.stations) {
    if (n >= 60) break;
    if (s.name.empty()) continue;
    JsonObject o = st.add<JsonObject>();
    o["n"] = s.name.c_str();
    o["b"] = shantyman::bandInfo(s.band).name;
    o["k"] = s.khz;
    n++;
  }
  JsonArray in = d["inet"].to<JsonArray>();
  for (size_t i = 0; i < tab.internet.size() && i < 40; i++) in.add(tab.internet[i].name.c_str());
  xSemaphoreTake(mu, portMAX_DELAY);
  for (int i = 0; i < 2; i++) d["links"][LINK_IDS[i]] = links[i].gen;  // the Lambda function checks tokens against these
  if (pairExp && (uint32_t)time(nullptr) > pairExp) clearPair();
  if (pairExp) {
    d["pair"]["h"] = pairHash;
    d["pair"]["exp"] = pairExp;
  } else {
    d["pair"] = nullptr;  // removes it from the shadow
  }
  xSemaphoreGive(mu);
  String js;
  serializeJson(d, js);
  xSemaphoreTake(mu, portMAX_DELAY);
  latest = js;
  xSemaphoreGive(mu);
}

void begin() {
  mu = xSemaphoreCreateMutex();
  load();
  mqtt.setBufferSize(8192);
  mqtt.setKeepAlive(60);
  mqtt.setCallback(onMessage);
  xTaskCreate(task, "cloud", 10240, nullptr, 1, nullptr);
}

bool configure(JsonVariantConst d, String& err) {
  if (d["pair"].is<bool>()) {  // true: a new link code (replacing any old one); false: cancel it
    xSemaphoreTake(mu, portMAX_DELAY);
    clearPair();
    xSemaphoreGive(mu);
    if (d["pair"].as<bool>()) {
      if (!online) return err = "The radio isn't connected to AWS right now, so a link code wouldn't reach it.", false;
      time_t now = time(nullptr);
      if (now < 1700000000) return err = "The radio's clock isn't set yet. Try again in a minute.", false;
      const char* abc = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";  // no 0/O, 1/I/L
      String code;
      for (int i = 0; i < 8; i++) code += abc[esp_random() % 31];
      uint8_t h[32];
      mbedtls_sha256((const unsigned char*)code.c_str(), code.length(), h, 0);
      char hex[65];
      for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", h[i]);
      xSemaphoreTake(mu, portMAX_DELAY);
      pairCode = code;
      pairHash = hex;
      pairExp = (uint32_t)now + PAIR_SECS;
      xSemaphoreGive(mu);
    }
    touchState(false);
    return true;
  }
  if (d["disconnect"].is<const char*>()) {  // sign one assistant out; it has to be linked again in its app
    int i = linkIndex(d["disconnect"]);
    if (i < 0) return err = "Unknown assistant.", false;
    xSemaphoreTake(mu, portMAX_DELAY);
    links[i].gen++;
    links[i].linkedAt = links[i].usedAt = 0;
    saveLinks();
    xSemaphoreGive(mu);
    touchState(false);
    return true;
  }
  Cfg n;
  xSemaphoreTake(mu, portMAX_DELAY);
  n = cfg;
  xSemaphoreGive(mu);
  if (d["name"].is<const char*>()) {
    String v = d["name"].as<const char*>();
    v.trim();
    if (!shantyman::validVoiceName(v.c_str())) {
      err = "Use 1–30 letters, digits or spaces for the name (e.g. Shantyman, Living room radio).";
      return false;
    }
    n.name = v;
  }
  if (d["endpoint"].is<const char*>()) {
    n.endpoint = d["endpoint"].as<const char*>();
    n.endpoint.trim();
  }
  if (d["thing"].is<const char*>() && strlen(d["thing"].as<const char*>())) {
    n.thing = d["thing"].as<const char*>();
    n.thing.trim();
  }
  if (d["linkGen"].is<JsonObjectConst>()) {  // from a backup: never lower a number (a disconnect stays a disconnect)
    xSemaphoreTake(mu, portMAX_DELAY);
    for (int i = 0; i < 2; i++) {
      uint32_t g = d["linkGen"][LINK_IDS[i]] | 0;
      if (g > links[i].gen) links[i].gen = g;
    }
    saveLinks();
    xSemaphoreGive(mu);
  }
  if (d["cert"].is<const char*>() && strlen(d["cert"].as<const char*>())) n.cert = d["cert"].as<const char*>();
  if (d["key"].is<const char*>() && strlen(d["key"].as<const char*>())) n.key = d["key"].as<const char*>();
  if (d["on"].is<bool>()) n.on = d["on"];
  if (n.cert.length() && n.cert.indexOf("BEGIN CERTIFICATE") < 0) return err = "That doesn't look like a certificate (PEM).", false;
  if (n.key.length() && n.key.indexOf("PRIVATE KEY") < 0) return err = "That doesn't look like a private key (PEM).", false;
  if (n.on && (!n.endpoint.length() || !n.cert.length() || !n.key.length()))
    return err = "Fill in the endpoint, certificate and key from the deploy script first.", false;
  if (n.cert.length() > 3900 || n.key.length() > 3900) return err = "The certificate or key is too long.", false;
  xSemaphoreTake(mu, portMAX_DELAY);
  cfg = n;
  save();
  lastError = "";
  xSemaphoreGive(mu);
  reconnect = true;
  touchState(false);
  return true;
}

void addStatus(JsonObject o) {
  xSemaphoreTake(mu, portMAX_DELAY);
  o["on"] = cfg.on;
  o["name"] = cfg.name;
  o["endpoint"] = cfg.endpoint;
  o["thing"] = cfg.thing;
  o["certSet"] = cfg.cert.length() > 0;
  o["keySet"] = cfg.key.length() > 0;
  o["error"] = lastError;
  if (pairExp && (uint32_t)time(nullptr) <= pairExp) {  // /api/cloud is admin-only
    o["pairCode"] = pairCode;
    o["pairExp"] = pairExp;
  }
  JsonArray as = o["assistants"].to<JsonArray>();
  for (int i = 0; i < 2; i++) {
    JsonObject a = as.add<JsonObject>();
    a["id"] = LINK_IDS[i];
    a["name"] = LINK_NAMES[i];
    a["linkedAt"] = links[i].linkedAt;
    a["usedAt"] = links[i].usedAt;
  }
  xSemaphoreGive(mu);
  o["connected"] = (bool)online;
}

void exportJson(JsonObject o) {
  xSemaphoreTake(mu, portMAX_DELAY);
  o["on"] = cfg.on;
  o["name"] = cfg.name;
  o["endpoint"] = cfg.endpoint;
  o["thing"] = cfg.thing;
  o["cert"] = cfg.cert;
  o["key"] = cfg.key;
  for (int i = 0; i < 2; i++) o["linkGen"][LINK_IDS[i]] = links[i].gen;  // so a restore can't revive old links
  xSemaphoreGive(mu);
}

}  // namespace cloud
