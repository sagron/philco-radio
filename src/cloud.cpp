#include "http_util.h"
#include "logbuf.h"
#include "cloud.h"

#include <HTTPClient.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_csr.h>
#include <time.h>

#include <algorithm>
#include <map>
#include <vector>

#include "app_state.h"
#include "bands.h"
#include "config.h"
#include "fw_update.h"
#include "light_color.h"
#include "light_fx.h"
#include "light_scenes.h"
#include "moods.h"
#include "lights.h"
#include "link_proto.h"
#include "radio.h"
#include "voice_logic.h"
#include "web.h"
#include "netconfig.h"
#include "secure/accounts.h"
#include "secure/acme.h"
#include "netlink.h"
#include "mem.h"
#include <esp_random.h>

namespace cloud {

// What this radio needs for voice control. It's filled in by "Set up voice control": the radio
// makes its own key, the voice service (VOICE_SERVICE_URL) gives it an AWS IoT thing and
// certificate for that key, and a secret for its own calls to the service.
struct Cfg {
  bool on = false;
  String name = "Shantyman", service = VOICE_SERVICE_URL, endpoint, thing, cert, key, radio, secret;
  String room;  // the room Google Home puts the radio and its lights in when they first appear ("" = it asks)
};
// The default sound profile's index (its name is kept, so it follows renames and removals: gone = the first).
static int profileDefaultIndex() {
  for (size_t i = 0; i < profiles.size(); i++)
    if (profiles[i].name.equalsIgnoreCase(state.profileDefault)) return (int)i;
  return 0;
}
static Cfg cfg;

// Links (Alexa or Google accounts that can control this radio), as the service lists them.
struct VLink {
  std::string id, assistant, acct, prof, name;
  std::string voice;  // what the assistant calls this radio, if not its name ("Shantyman 2": two share a name)
  uint32_t at = 0, used = 0;
};
// A link code a signed-in account asked for (one per account at a time).
struct Code {
  String code, prof, name;
  uint32_t exp = 0;
};
// Work for the cloud task (network calls never run on the web server's task).
struct Job {
  enum Kind { Setup, Pair, Unlink, Refresh, Reprofile } kind;
  std::string acct, prof, name, link;
};

static SemaphoreHandle_t mu;  // guards everything below that the app reads
static std::vector<VLink> links;
static std::map<std::string, Code> codes;        // account → its current code
static std::map<std::string, String> jobErrors;  // account → why its last request failed
static std::vector<Job> jobs;
static bool settingUp = false;
static uint32_t linksAt = 0;  // millis of the last link list (0 = fetch soon)
static WiFiClientSecure tls;
static PubSubClient mqtt;
static String lastError, cmdTopic, shadowTopic;
static volatile bool online = false;  // set by the cloud task; the app never touches the MQTT client
static volatile bool reconnect = false;
static uint32_t lastTry = 0;
static String latest, sent;  // shadow "reported" JSON: built by the main loop, sent by the task
static uint32_t lastSent = 0;

struct Lock {
  Lock() { xSemaphoreTake(mu, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(mu); }
};
static uint32_t nowUnix() { time_t t = time(nullptr); return t > 1700000000 ? (uint32_t)t : 0; }

bool allowed(const char* c) { return shantyman::voiceCommandAllowed(c); }
String voiceName() {
  Lock l;
  return cfg.name;
}

static void load() {
  Preferences p;
  p.begin("cloud", true);
  cfg.on = p.getBool("on", false);
  cfg.name = p.getString("name", "Shantyman");
  cfg.room = p.getString("room", "");
  netcfg::setRadioName(cfg.name);  // the network name follows it unless set by hand
  cfg.service = p.getString("service", VOICE_SERVICE_URL);
  cfg.endpoint = p.getString("endpoint", "");
  cfg.thing = p.getString("thing", "");
  cfg.cert = p.getString("cert", "");
  cfg.key = p.getString("key", "");
  cfg.radio = p.getString("radio", "");
  cfg.secret = p.getString("secret", "");
  p.end();
}
static void save() {  // caller holds mu
  Preferences p;
  p.begin("cloud", false);
  p.putBool("on", cfg.on);
  p.putString("name", cfg.name);
  p.putString("room", cfg.room);
  p.putString("service", cfg.service);
  p.putString("endpoint", cfg.endpoint);
  p.putString("thing", cfg.thing);
  p.putString("cert", cfg.cert);
  p.putString("key", cfg.key);
  p.putString("radio", cfg.radio);
  p.putString("secret", cfg.secret);
  p.end();
}
static bool isSetUp() { return cfg.radio.length() && cfg.cert.length() && cfg.key.length() && cfg.endpoint.length(); }

// A command (or {"cmds":[…]}) from the Lambda function; each one checked, then queued like a
// member's command from the app. Notices about links are handled here.
static void onMessage(char* topic, byte* payload, unsigned int len) {
  JsonDocument d;
  if (deserializeJson(d, payload, len)) return;
  String prof = d["profile"] | "";  // the link's profile: its own scenes and moods
  auto run = [&prof](JsonVariantConst c) {
    const char* name = c["cmd"] | "";
    if (!strcmp(name, "voiceLinked")) {  // someone linked Alexa or Google with a code from here
      VLink v;
      v.id = (const char*)(c["link"] | "");
      v.assistant = (const char*)(c["who"] | "");
      v.acct = (const char*)(c["acct"] | "");
      v.prof = (const char*)(c["prof"] | "");
      v.name = (const char*)(c["name"] | "");
      v.at = v.used = c["t"] | 0;
      if (v.id.empty()) return;
      Lock l;
      links.erase(std::remove_if(links.begin(), links.end(), [&](const VLink& x) { return x.id == v.id; }), links.end());
      links.push_back(v);
      auto it = codes.find(v.acct);
      if (it != codes.end() && it->second.prof == v.prof.c_str()) codes.erase(it);  // spent
      linksAt = 0;  // fetch the list again soon (a code can name several radios)
      return;
    }
    if (!strcmp(name, "voiceName")) {  // found at discovery: another linked radio has the same name
      std::string id = (const char*)(c["link"] | ""), voice = (const char*)(c["voice"] | "");
      Lock l;
      for (auto& x : links)
        if (x.id == id) x.voice = voice;
      return;
    }
    if (!strcmp(name, "voiceUsed")) {
      std::string id = (const char*)(c["link"] | "");
      uint32_t t = c["t"] | 0;
      Lock l;
      for (auto& x : links)
        if (x.id == id) x.used = t;
      return;
    }
    if (!allowed(name)) {
      log_w("cloud: refused command '%s'", name);
      return;
    }
    String js;
    serializeJson(c, js);
    // Voice linked to a limited profile gets its controls (accounts.h).
    shantyman::Role role = accounts::profileLimited(prof.c_str()) ? shantyman::Role::Limited : shantyman::Role::Member;
    web::enqueueCommand(js.c_str(), (uint8_t)role, prof.c_str());
  };
  if (d["cmds"].is<JsonArrayConst>())
    for (JsonVariantConst c : d["cmds"].as<JsonArrayConst>()) run(c);
  else run(d.as<JsonVariantConst>());
}

static void setError(const String& e) {
  Lock l;
  lastError = e;
}

// ---- calls to the voice service (HTTPS, from the cloud task only)
static int post(const String& path, JsonDocument& body, JsonDocument& reply) {
  String url, out;
  {
    Lock l;
    url = cfg.service + path;
  }
  WiFiClientSecure c;
  c.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  HTTPClient h;
  h.setTimeout(15000);
  if (!h.begin(c, url)) return -1;
  h.addHeader("Content-Type", "application/json");
  String b;
  serializeJson(body, b);
  int code = h.POST(b);
  if (code > 0 && !httpcap::body(h, 64 * 1024, out)) code = -1;  // a voice-service reply is a few kB
  h.end();
  reply.clear();
  if (out.length()) deserializeJson(reply, out);
  return code;
}
static String why(int code, JsonDocument& reply) {
  const char* e = reply["error"] | "";
  if (*e) return e;
  return code < 0 ? "Couldn't reach the voice service. Check the internet connection." : "The voice service answered " + String(code) + ".";
}

// The radio's own key, and a certificate request for it (the key never leaves the radio).
static bool makeKeyAndCsr(String& keyPem, String& csrPem) {
  Scratch buf(2048);
  if (!buf.ok()) return false;
  mbedtls_pk_context pk;
  mbedtls_entropy_context ent;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_x509write_csr req;
  mbedtls_pk_init(&pk);
  mbedtls_entropy_init(&ent);
  mbedtls_ctr_drbg_init(&drbg);
  mbedtls_x509write_csr_init(&req);
  bool ok = false;
  do {
    const char* pers = "shantyman-voice";
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char*)pers, strlen(pers))) break;
    if (mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY))) break;
    if (mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(pk), mbedtls_ctr_drbg_random, &drbg)) break;
    if (mbedtls_pk_write_key_pem(&pk, buf.data(), buf.size())) break;
    keyPem = buf.chars();
    mbedtls_x509write_csr_set_md_alg(&req, MBEDTLS_MD_SHA256);
    mbedtls_x509write_csr_set_key(&req, &pk);
    if (mbedtls_x509write_csr_set_subject_name(&req, "CN=Shantyman radio")) break;
    if (mbedtls_x509write_csr_pem(&req, buf.data(), buf.size(), mbedtls_ctr_drbg_random, &drbg)) break;
    csrPem = buf.chars();
    ok = true;
  } while (false);
  mbedtls_x509write_csr_free(&req);
  mbedtls_pk_free(&pk);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&ent);
  return ok;  // the buffer, with the key in it, is wiped as it's freed
}

static void doSetup() {
  String key, csr;
  if (!makeKeyAndCsr(key, csr)) {
    Lock l;
    settingUp = false;
    lastError = "Couldn't make the radio's key.";
    return;
  }
  JsonDocument b, r;
  b["csr"] = csr;
  b["fw"] = FW_VERSION;
  int code = post("/register", b, r);
  Lock l;
  settingUp = false;
  if (code != 200 || !r["radio"].is<const char*>()) {
    lastError = why(code, r);
    return;
  }
  cfg.radio = r["radio"].as<const char*>();
  cfg.thing = r["thing"] | "";
  cfg.endpoint = r["endpoint"] | "";
  cfg.cert = r["cert"] | "";
  cfg.secret = r["secret"] | "";
  cfg.key = key;
  cfg.on = true;
  save();
  links.clear();
  codes.clear();
  lastError = "";
  reconnect = true;
  linksAt = 0;
  log_event("cloud: set up as %s", cfg.thing.c_str());
}

static void radioCall(JsonDocument& b) {
  Lock l;
  b["radio"] = cfg.radio;
  b["secret"] = cfg.secret;
}

static void doJob(const Job& j) {
  JsonDocument b, r;
  radioCall(b);
  if (j.kind == Job::Pair) {
    b["op"] = "pair";
    b["acct"] = j.acct;
    b["prof"] = j.prof;
    b["name"] = j.name;
    int code = post("/radio", b, r);
    Lock l;
    if (code == 200 && r["code"].is<const char*>()) {
      Code c;
      c.code = r["code"].as<const char*>();
      c.prof = j.prof.c_str();
      c.name = j.name.c_str();
      uint32_t exp = r["exp"] | 0, now = nowUnix();
      c.exp = exp ? exp : now + 600;
      codes[j.acct] = c;
      jobErrors.erase(j.acct);
    } else {
      jobErrors[j.acct] = why(code, r);
    }
  } else if (j.kind == Job::Reprofile) {
    b["op"] = "reprofile";
    b["link"] = j.link;
    b["prof"] = j.prof;
    b["name"] = j.name;
    int code = post("/radio", b, r);
    Lock l;
    if (code == 200) {
      for (auto& v : links)
        if (v.id == j.link) v.prof = j.prof, v.name = j.name;
      jobErrors.erase(j.acct);
    } else {
      jobErrors[j.acct] = why(code, r);
    }
  } else if (j.kind == Job::Unlink) {
    b["op"] = "unlink";
    b["link"] = j.link;
    int code = post("/radio", b, r);
    Lock l;
    if (code == 200) {
      links.erase(std::remove_if(links.begin(), links.end(), [&](const VLink& x) { return x.id == j.link; }), links.end());
      jobErrors.erase(j.acct);
    } else {
      jobErrors[j.acct] = why(code, r);
    }
  } else if (j.kind == Job::Refresh) {
    b["op"] = "links";
    int code = post("/radio", b, r);
    if (code != 200) return;
    std::vector<VLink> list;
    for (JsonObject o : r["links"].as<JsonArray>()) {
      VLink v;
      v.id = (const char*)(o["id"] | "");
      v.assistant = (const char*)(o["assistant"] | "");
      v.acct = (const char*)(o["acct"] | "");
      v.prof = (const char*)(o["prof"] | "");
      v.name = (const char*)(o["name"] | "");
      v.voice = (const char*)(o["voice"] | "");
      v.at = o["at"] | 0;
      list.push_back(v);
    }
    Lock l;
    for (auto& v : list)  // keep "last used" notes we already have
      for (auto& old : links)
        if (old.id == v.id) v.used = old.used;
    links = list;
  }
}

static void work(uint32_t now) {
  if (!netlink::up()) {
    if (mqtt.connected()) mqtt.disconnect();
    online = false;
    return;
  }
  // Requests from the app first (one per pass).
  bool setup = false;
  Job job{Job::Refresh};
  bool haveJob = false;
  {
    Lock l;
    setup = settingUp;
    if (!setup && !jobs.empty() && isSetUp()) {
      job = jobs.front();
      jobs.erase(jobs.begin());
      haveJob = true;
    } else if (!setup && isSetUp() && cfg.on && (!linksAt || now - linksAt > 15UL * 60 * 1000)) {
      linksAt = now ? now : 1;
      haveJob = true;  // the link list, now and then
    }
  }
  if (setup) return doSetup();
  if (haveJob) doJob(job);

  Cfg c;
  {
    Lock l;
    c = cfg;
  }
  if (reconnect) {
    reconnect = false;
    if (mqtt.connected()) mqtt.disconnect();
    lastTry = 0;
    sent = "";
  }
  if (!c.on || !c.endpoint.length() || !c.cert.length() || !c.key.length()) {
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
    clientId = c.thing;  // the IoT policy only lets a radio connect as its own thing
    tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());  // Amazon's roots are in it
    tls.setCertificate(certBuf.c_str());
    tls.setPrivateKey(keyBuf.c_str());
    mqtt.setClient(tls);
    mqtt.setServer(host.c_str(), 8883);
    cmdTopic = "shantyman/" + c.thing + "/cmd";
    shadowTopic = "$aws/things/" + c.thing + "/shadow/update";
    if (!mqtt.connect(clientId.c_str())) {
      setError("Can't connect to the voice service (MQTT state " + String(mqtt.state()) + "). It tries again every 30 seconds.");
      online = false;
      touchState(false);
      return;
    }
    mqtt.subscribe(cmdTopic.c_str(), 1);
    setError("");
    sent = "";
    touchState(false);
    log_event("cloud: connected as %s", c.thing.c_str());
  }
  mqtt.loop();
  if (online != mqtt.connected()) { online = mqtt.connected(); touchState(false); }
  // Report the state when it changes (at most every 2 s), and at least every 5 minutes so
  // the assistants can tell the radio is online.
  String now_;
  {
    Lock l;
    now_ = latest;
  }
  if (now_.length() && ((now_ != sent && now - lastSent > 2000) || now - lastSent > 300000)) {
    String doc = "{\"state\":{\"reported\":" + now_ + "}}";
    if (mqtt.publish(shadowTopic.c_str(), doc.c_str())) {
      sent = now_;
      lastSent = now;
    }
  }
}

// "Find my radio": while it's on (and the owner hasn't turned it off in the app or on the setup page),
// the radio tells the voice service its address on the home network when it starts, when the
// address changes and then once an hour (2 minutes later if a report fails), so any phone
// at home can open <service>/find instead of relying on ".local" names. Only the address, its name
// on the home network (shantyman.local, which stays when the address changes) and a random id go;
// the service keeps them 2 hours after the last report (one may go missing) and shows them to that
// same internet connection, so the page lists the radios that are on.
String secureName();
static String findId;
static void findMe(uint32_t now) {
  static uint32_t last = 0;
  static bool listed = false;  // reported, and not taken off yet
  if (!netlink::up() || (uint32_t)netlink::ip() == 0) return;
  static uint32_t wait = 0;
  if (netcfg::takeIpChanged()) last = 0;  // a new address: reported now, not in up to an hour
  if (!netcfg::findMeAllowed()) {
    if (!listed) {
      last = 0;  // turned on again: reported straight away
      return;
    }
    if (last && now - last < 120000) return;  // a failed take-off: again in 2 minutes
    // Turned off: off the page now, not in 2 hours.
    JsonDocument b, r;
    b["id"] = findId;
    b["forget"] = true;
    int code = post("/announce", b, r);
    if (code == 200 || code == 400) listed = false;
    last = listed ? now : 0;
    log_i("find-my-radio: taken off (%d)", code);
    return;
  }
  if (last && now - last < wait) return;
  last = now;
  JsonDocument b, r;
  b["ip"] = netlink::ip().toString();
  b["id"] = findId;
  b["local"] = netcfg::liveHostName();  // "shantyman": the page shows shantyman.local too
  {
    String n = secureName();  // links then use its own name (no certificate warning)
    if (n.length()) b["name"] = n;
  }
  int code = post("/announce", b, r);
  if (code == 200) listed = true;
  wait = code == 200 ? 3600000UL : 120000UL;
  log_i("find-my-radio: announced %s (%d)", netlink::ip().toString().c_str(), code);
}

bool radioCall(const char* op, JsonDocument& body, JsonDocument& reply, String& err) {
  {
    Lock l;
    if (!cfg.radio.length() || !cfg.secret.length()) {
      err = "Voice control isn't set up on this radio.";
      return false;
    }
    body["radio"] = cfg.radio;
    body["secret"] = cfg.secret;
  }
  body["op"] = op;
  int code = post("/radio", body, reply);
  if (code == 200) return true;
  err = why(code, reply);
  return false;
}

// This radio's own internet name (<radio id>.r.shantyman.dev) from the voice service: it points at
// the radio's home address, kept up to date (a new DHCP address too), and the radio gets a Let's
// Encrypt certificate for it, so browsers stop warning. Some routers refuse internet names that
// lead to home addresses ("DNS rebinding protection"), so the radio checks the name works here
// before the app offers it (QR codes keep the number otherwise).
static String dnsName, secureCached;
static volatile bool nameOk = false;
static void nameTick(uint32_t now) {
  static uint32_t lastAsk = 0, addrFailAt = 0, lastCheck = 0;
  static String addrSent;
  if (!netlink::up() || (uint32_t)netlink::ip() == 0) return;
  String name;
  {
    Lock l;
    if (!cfg.on || !isSetUp() || !cfg.secret.length()) return;
    name = dnsName;
  }
  if (!name.length()) {
    if (lastAsk && now - lastAsk < 3600000UL) return;
    lastAsk = now;
    JsonDocument b, r;
    String err;
    if (!radioCall("dns-name", b, r, err)) {
      log_event("radio name: %s", err.c_str());
      return;
    }
    name = r["name"] | "";
    if (!name.length()) return;
    {
      Lock l;
      dnsName = name;
    }
    acme::useServiceName(name);
  }
  String ip = netlink::ip().toString();
  if (ip != addrSent && (!addrFailAt || now - addrFailAt > 600000UL)) {
    JsonDocument b, r;
    String err;
    b["ip"] = ip;
    if (radioCall("dns-addr", b, r, err)) {
      addrSent = ip;
      addrFailAt = 0;
      lastCheck = 0;  // check the name again now
    } else {
      addrFailAt = now;
      log_w("radio name: address not updated: %s", err.c_str());
    }
  }
  if (!lastCheck || now - lastCheck > 600000UL) {
    lastCheck = now;
    IPAddress got;
    bool ok = WiFi.hostByName(name.c_str(), got) == 1 && got == netlink::ip();
    String secure = ok && acme::issuedFor() == name ? name : String();
    bool changed;
    {
      Lock l;
      changed = secure != secureCached || ok != nameOk;
      secureCached = secure;
      nameOk = ok;
    }
    if (changed) touchState(false);
  }
}
String secureName() {
  Lock l;
  return secureCached;
}

static void task(void*) {
  for (;;) {
    findMe(millis());
    nameTick(millis());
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
  if (now - last < 1000) return;
  String name, room;
  {
    Lock l;  // the app can change these at the same moment
    if (!cfg.on || !cfg.radio.length()) return;
    name = cfg.name;
    room = cfg.room;
  }
  last = now;
  JsonDocument d;
  d["name"] = name;
  if (room.length()) d["room"] = room;
  d["power"] = state.power;
  d["volume"] = state.volume;
  d["muted"] = state.muted;
  d["src"] = sourceCode();
  // What's connected, always sent (the shadow keeps old fields, so a missing one wouldn't clear):
  d["tv"] = state.tvInput != 0;            // a TV input is wired: Alexa and Google offer a TV source
  d["phono"] = state.hasPhono;             // no turntable: Alexa and Google leave Phono out
  d["usb"] = state.usbDrive != 1;          // false: no USB drive right now
  d["lib"] = state.mediaServers != 0;      // false: no media server found
  d["khz"] = state.currentKhz();
  d["station"] = state.castFrom.length() ? state.castFrom : state.stationName;  // "Google Cast" while one plays
  d["playing"] = state.npPlaying;
  // Not the track ("now playing"): Alexa and Google have nowhere to show it, so it would only be
  // listening history kept in AWS. The station name is used (Alexa's channel callSign).
  d["profile"] = state.profile;
  d["profileDefault"] = profileDefaultIndex();
  JsonArray pr = d["profiles"].to<JsonArray>();
  for (auto& p : profiles) pr.add(p.name);
  d["treble"] = state.treble;
  d["bass"] = state.bass;
  d["subOn"] = state.subOn;
  d["sleepMin"] = state.sleepAt ? (int)(((int32_t)(state.sleepAt - millis()) + 59999) / 60000) : 0;
  {  // all the lights as showing now (the on or off look): dial, drawer light, light zones, scenes
    int m = lights::colorMode();  // 6 with the radio off: the off look's dial
    bool dialLit = state.ledColor[m][0] != 0;  // the off look's dial is dark until given a color
    d["lights"] = dialLit ? (state.brightness * 100 + 127) / 255 : 0;
    d["dialHex"] = shantyman::rgbwToHex(state.ledColor[m][0]).c_str();
    d["fx"] = shantyman::lightFxName((shantyman::LightFx)state.ledFx[m]);
    d["drawerOn"] = state.drawerLight;
    d["drawerPct"] = (state.drawerBright * 100 + 127) / 255;
    d["drawerHex"] = shantyman::rgbwToHex(state.ledColor[m][1]).c_str();
    for (int a = 0; a < AMB_COUNT; a++) {  // backN/On/Pct/Hex/Name, floorN/..., z2N/...; N 0: not fitted, not offered by voice
      const AmbientLight& L = state.amb[a];
      String p = ambName(a);
      d[p + "N"] = L.fitted() ? (L.out == AmbOut::Lamp ? 1 : L.leds) : 0;
      if (L.used) d[p + "Name"] = L.name;
      d[p + "On"] = L.on;
      d[p + "Pct"] = (L.bright * 100 + 127) / 255;
      d[p + "Hex"] = shantyman::rgbwToHex(L.color).c_str();
    }
    // Scenes and moods (moods are scenes to Alexa and Google too), as [{id, name}]: everyone's,
    // and under "mine" each profile's own; the voice service adds the link's profile's.
    JsonDocument ps, pm;
    scenes::forVoice(d["scenes"].to<JsonArray>(), ps.to<JsonObject>());
    moods::forVoice(d["moods"].to<JsonArray>(), pm.to<JsonObject>());
    JsonObject mine = d["mine"].to<JsonObject>();
    for (JsonPair kv : ps.as<JsonObject>()) mine[kv.key()]["scenes"] = kv.value();
    for (JsonPair kv : pm.as<JsonObject>()) mine[kv.key()]["moods"] = kv.value();
    d["scene"] = scenes::idOf(scenes::current());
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
  String js;
  serializeJson(d, js);
  xSemaphoreTake(mu, portMAX_DELAY);
  latest = js;
  xSemaphoreGive(mu);
}

String radioId() { return findId; }
String serviceUrl() {
  Lock l;
  return cfg.service;
}

void begin() {
  mu = xSemaphoreCreateMutex();
  mem::mustStart(mu, "cloud (lock)");
  load();
  {
    Preferences p;
    p.begin("cloud", false);
    findId = p.getString("findId", "");
    if (findId.length() != 32) {  // the radio's own id: 128 random bits, made once
      char h[33];
      snprintf(h, sizeof h, "%08lx%08lx%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random(),
               (unsigned long)esp_random(), (unsigned long)esp_random());
      findId = h;
      p.putString("findId", findId);
    }
    p.end();
  }
  netcfg::takeFreshSetup();  // (earlier firmware listed the radio only for an hour after setup)
  mqtt.setBufferSize(8192);
  mqtt.setKeepAlive(60);
  mqtt.setCallback(onMessage);
  mem::mustStart(xTaskCreate(task, "cloud", 14336, nullptr, 1, nullptr) == pdPASS, "cloud (task)");  // key generation and TLS need room
}

// ---- from the app (admin, POST /api/cloud): {on, name, service, setup, forget}
bool configure(JsonVariantConst d, String& err) {
  if (d["forget"] | false) {  // this radio stops being set up; it can be set up again as a new radio
    { JsonDocument b, r; String e; radioCall("dns-forget", b, r, e); }  // best effort: its internet name goes too
    Lock l;
    cfg = Cfg();
    save();
    links.clear();
    codes.clear();
    jobs.clear();
    lastError = "";
    reconnect = true;
    return true;
  }
  Lock l;
  if (d["name"].is<const char*>()) {
    String v = d["name"].as<const char*>();
    v.trim();
    if (!shantyman::validVoiceName(v.c_str())) return err = "Use 1–30 letters, digits or spaces for the name (e.g. Shantyman, Living room radio).", false;
    cfg.name = v;
    netcfg::setRadioName(v);
  }
  if (d["room"].is<const char*>()) {
    String v = d["room"].as<const char*>();
    v.trim();
    if (v.length() && !shantyman::validVoiceName(v.c_str())) return err = "Use 1–30 letters, digits or spaces for the room (e.g. Living room).", false;
    cfg.room = v;
  }
  if (d["service"].is<const char*>()) {
    String v = d["service"].as<const char*>();
    v.trim();
    while (v.endsWith("/")) v.remove(v.length() - 1);
    if (!v.length()) v = VOICE_SERVICE_URL;
    if (!v.startsWith("https://")) return err = "The voice service address starts with https://.", false;
    cfg.service = v;
  }
  if (d["setup"] | false) {
    if (settingUp) return err = "Already setting up.", false;
    settingUp = true;
    lastError = "";
  }
  if (d["on"].is<bool>()) cfg.on = d["on"];
  // A backup carries the radio's identity: restored, the radio carries on as itself.
  if (d["radio"].is<const char*>() && d["cert"].is<const char*>() && d["key"].is<const char*>()) {
    auto fits = [&](const char* k, size_t n) { return strlen(d[k] | "") <= n; };
    if (!fits("radio", 64) || !fits("thing", 128) || !fits("endpoint", 256) || !fits("cert", 8192) || !fits("key", 8192) || !fits("secret", 256))
      return err = "That backup's voice settings don't look right.", false;
    cfg.radio = d["radio"].as<const char*>();
    cfg.thing = d["thing"] | "";
    cfg.endpoint = d["endpoint"] | "";
    cfg.cert = d["cert"].as<const char*>();
    cfg.key = d["key"].as<const char*>();
    cfg.secret = d["secret"] | "";
  }
  save();
  reconnect = true;
  touchState(false);
  return true;
}

void addStatus(JsonObject o) {  // goes to every signed-in screen: no codes, keys or secrets
  Lock l;
  o["on"] = cfg.on;
  o["name"] = cfg.name;
  o["room"] = cfg.room;
  o["setUp"] = isSetUp();
  o["settingUp"] = settingUp;
  o["service"] = cfg.service;
  o["error"] = lastError;
  o["connected"] = (bool)online;
}

// ---- per account (any signed-in member; /api/voice)
void voiceJson(const std::string& acct, bool admin, JsonObject o) {
  Lock l;
  o["setUp"] = isSetUp();
  o["settingUp"] = settingUp;
  o["on"] = cfg.on;
  o["connected"] = (bool)online;
  o["name"] = cfg.name;
  o["admin"] = admin;
  if (admin) o["error"] = lastError;
  uint32_t now = nowUnix();
  auto it = codes.find(acct);
  if (it != codes.end() && (!now || it->second.exp > now)) {
    JsonObject c = o["code"].to<JsonObject>();
    c["code"] = it->second.code;
    c["exp"] = it->second.exp;
    c["prof"] = it->second.prof;
    c["name"] = it->second.name;
  }
  bool busy = false;
  for (auto& j : jobs)
    if (j.acct == acct) busy = true;
  o["busy"] = busy;
  auto e = jobErrors.find(acct);
  if (e != jobErrors.end()) o["jobError"] = e->second;
  JsonArray a = o["links"].to<JsonArray>();
  for (auto& v : links) {
    if (!admin && v.acct != acct) continue;  // members see their own; admins see everyone's
    JsonObject x = a.add<JsonObject>();
    x["id"] = v.id;
    x["assistant"] = v.assistant;
    x["acct"] = v.acct;
    x["prof"] = v.prof;
    x["name"] = v.name;
    if (!v.voice.empty()) x["voice"] = v.voice;
    x["at"] = v.at;
    x["used"] = v.used;
    x["mine"] = v.acct == acct;
  }
}

static bool queue(Job j, String& err) {
  Lock l;
  if (!isSetUp()) return err = "Voice control isn't set up on this radio yet.", false;
  if (jobs.size() >= 8) return err = "Busy. Try again in a moment.", false;
  jobErrors.erase(j.acct);
  jobs.push_back(j);
  return true;
}
bool requestCode(const std::string& acct, const std::string& prof, const std::string& name, String& err) {
  {
    Lock l;
    codes.erase(acct);  // a new code replaces this account's old one
  }
  return queue(Job{Job::Pair, acct, prof, name, ""}, err);
}
bool requestUnlink(const std::string& link, const std::string& acct, bool admin, String& err) {
  {
    Lock l;
    bool found = false;
    for (auto& v : links)
      if (v.id == link) {
        found = true;
        if (!admin && v.acct != acct) return err = "Only an admin can disconnect someone else's link.", false;
      }
    if (!found) return err = "That link isn't on this radio.", false;
  }
  return queue(Job{Job::Unlink, acct, "", "", link}, err);
}
std::string linkAccount(const std::string& link) {
  Lock l;
  for (auto& v : links)
    if (v.id == link) return v.acct;
  return "";
}
bool requestReprofile(const std::string& link, const std::string& acct, bool admin, const std::string& prof, const std::string& profName,
                      String& err) {
  {
    Lock l;
    const VLink* v = nullptr;
    for (auto& x : links)
      if (x.id == link) v = &x;
    if (!v) return err = "That link isn't on this radio.", false;
    if (!admin && v->acct != acct) return err = "Only an admin can change someone else's link.", false;
  }
  return queue(Job{Job::Reprofile, acct, prof, profName, link}, err);
}
void requestRefresh() {
  Lock l;
  linksAt = 0;
}

}  // namespace cloud
