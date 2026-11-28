#include "web.h"

#include <ArduinoJson.h>
#include <AsyncJson.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_random.h>

#include "app_state.h"
#include "commands.h"
#include "config.h"
#include "dial.h"
#include "net_task.h"
#include "netconfig.h"
#include "radio.h"
#include "sked_update.h"

using philco::Band;

namespace web {

static AsyncWebServer server(80);
static AsyncWebSocket ws("/ws");
static String sessionToken;
static String uiPassword;

// Web handlers run in the network task. They never touch state directly: commands are
// queued here and executed by web::loop() on the main loop.
struct WebCmd {
  char json[256];
};
static QueueHandle_t cmdQueue;
static SemaphoreHandle_t pendingLock;
static String pendingStations;
static volatile bool pendingRestart = false;
static volatile bool pendingWifiReset = false;

static String newToken() {
  char buf[33];
  for (int i = 0; i < 16; i++) snprintf(buf + i * 2, 3, "%02x", (unsigned)(esp_random() & 0xFF));
  return String(buf);
}

static String stateJson() {
  JsonDocument d;
  d["type"] = "state";
  d["power"] = state.power;
  d["source"] = sourceName(state.source);
  d["band"] = philco::bandInfo(state.band).name;
  d["khz"] = state.currentKhz();
  JsonObject khz = d["bandKhz"].to<JsonObject>();
  for (int b = 0; b < philco::BAND_COUNT; b++) khz[philco::BANDS[b].name] = state.khz[b];
  JsonArray favs = d["favorites"].to<JsonArray>();
  for (uint32_t f : state.favorites[static_cast<int>(state.band)]) favs.add(f);
  d["volume"] = state.volume;
  d["muted"] = state.muted;
  d["treble"] = state.treble;
  d["bass"] = state.bass;
  d["sub"] = state.subOn;
  d["profile"] = state.profile;
  d["profileModified"] = state.profileModified;
  JsonArray pr = d["profiles"].to<JsonArray>();
  for (const auto& p : profiles) pr.add(p.name);
  d["brightness"] = state.brightness;
  d["onStation"] = state.onStation;
  d["station"] = state.stationName;
  d["nowPlaying"] = state.nowPlaying;
  d["streamError"] = state.streamError;
  d["netOk"] = state.netOk;
  d["pairing"] = state.pairing;
  d["dialHomed"] = dial::homed();
  d["utcMinute"] = radio::utcMinute();
  d["utcWday"] = radio::utcWday();
  d["sleepMin"] = state.sleepAt ? (int)(((int32_t)(state.sleepAt - millis()) + 59999) / 60000) : 0;
  d["dialPos"] = dial::position();
  d["wiimHost"] = netcfg::wiimHost();
  d["zip"] = state.zip;
  d["stRev"] = radio::revision();
  sked::addStatus(d["sked"].to<JsonObject>());
  JsonArray cal = d["cal"].to<JsonArray>();
  for (const auto& p : dial::map().points(state.band)) {
    JsonArray pt = cal.add<JsonArray>();
    pt.add(p.khz);
    pt.add(p.steps);
  }
  String out;
  serializeJson(d, out);
  return out;
}

static void handleCommand(const char* text) {
  JsonDocument d;
  if (deserializeJson(d, text)) return;
  const char* c = d["cmd"] | "";
  if (!strcmp(c, "power")) cmd::setPower(d["on"] | false);
  else if (!strcmp(c, "volume")) cmd::setVolume(d["value"] | state.volume);
  else if (!strcmp(c, "mute")) cmd::setMute(d["on"] | !state.muted);
  else if (!strcmp(c, "source")) {
    Source s;
    Band b;
    const char* name = d["name"] | "";
    if (philco::bandFromName(name, b)) {
      if (!state.power) cmd::setPower(true);
      radio::selectBand(b);
    } else if (sourceFromName(name, s)) {
      cmd::selectSource(s);
    }
  } else if (!strcmp(c, "tune")) radio::tuneTo(d["khz"] | state.currentKhz());
  else if (!strcmp(c, "step")) radio::tuneBy(d["dir"] | 1);
  else if (!strcmp(c, "next")) radio::nextStation(d["dir"] | 1);
  else if (!strcmp(c, "favorite")) radio::toggleFavorite();
  else if (!strcmp(c, "treble")) cmd::setTreble(d["value"] | 0);
  else if (!strcmp(c, "bass")) cmd::setBass(d["value"] | 0);
  else if (!strcmp(c, "sub")) cmd::setSub(d["on"] | true);
  else if (!strcmp(c, "profile")) cmd::selectProfile(d["index"] | 0);
  else if (!strcmp(c, "saveProfile")) cmd::saveProfile();
  else if (!strcmp(c, "pair")) cmd::startPairing();
  else if (!strcmp(c, "cancelPair")) cmd::cancelPairing();
  else if (!strcmp(c, "track")) cmd::trackSkip(d["dir"] | 1);
  else if (!strcmp(c, "sleep")) cmd::setSleep(d["minutes"] | 0);
  // Dial calibration
  else if (!strcmp(c, "jog")) dial::jog(d["steps"] | 0);
  else if (!strcmp(c, "home")) dial::home();
  else if (!strcmp(c, "calAdd")) dial::addCalPoint(state.band, d["khz"] | state.currentKhz());
  else if (!strcmp(c, "calClear")) dial::clearCal(state.band);
  else if (!strcmp(c, "calSave")) dial::saveCalibration();
  else if (!strcmp(c, "calBand")) {
    Band b;
    if (philco::bandFromName(d["band"] | "", b)) state.band = b;  // pick band without playing
  }
  // Settings
  else if (!strcmp(c, "setWiim")) {
    String host = d["host"] | "";
    host.trim();
    if (!host.isEmpty()) {
      netcfg::setWiimHost(host);
      net::setHost(host.c_str());
    }
  } else if (!strcmp(c, "setZip")) {
    String z = d["zip"] | "";
    z.trim();
    if (z.length() <= 10) {
      state.zip = z;
      touchState();
    }
  } else if (!strcmp(c, "skedNow")) sked::updateNow();
  else if (!strcmp(c, "skedAuto")) sked::setAuto(d["on"] | true);
  else if (!strcmp(c, "wifiReset")) pendingWifiReset = true;
  else if (!strcmp(c, "brightness")) {
    state.brightness = constrain((int)(d["value"] | 180), 10, 255);
    touchState();
  }
  touchState(false);  // always echo the resulting state
}

static void onWsEvent(AsyncWebSocket*, AsyncWebSocketClient* client, AwsEventType type, void* arg,
                      uint8_t* data, size_t len) {
  if (type == WS_EVT_CONNECT) {
    touchState(false);  // new client gets a full state push
  } else if (type == WS_EVT_DATA) {
    AwsFrameInfo* info = (AwsFrameInfo*)arg;
    if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT &&
        len < sizeof(WebCmd::json)) {
      WebCmd c;
      memcpy(c.json, data, len);
      c.json[len] = 0;
      xQueueSend(cmdQueue, &c, 0);
    }
  }
}

static String setupUrl() { return "http://" + WiFi.softAPIP().toString() + "/setup.html"; }

// Setup-network routes. Registered first and filtered to the "Philco-Setup" access point,
// so they're live whenever that network is open and invisible on your home WiFi.
static void registerSetupRoutes() {
  server.on("/api/scan", HTTP_GET, [](AsyncWebServerRequest* r) {
    JsonDocument d;
    JsonArray a = d.to<JsonArray>();
    int n = WiFi.scanComplete();
    for (int i = 0; i < n; i++) a.add(WiFi.SSID(i));
    if (n == WIFI_SCAN_FAILED) WiFi.scanNetworks(true);
    String out;
    serializeJson(d, out);
    r->send(200, "application/json", out);
  }).setFilter(ON_AP_FILTER);
  server.on("/api/setup", HTTP_POST, [](AsyncWebServerRequest* r) {
    auto val = [&](const char* k) { return r->hasParam(k, true) ? r->getParam(k, true)->value() : String(); };
    if (netcfg::save(val("ssid"), val("pass"), val("wiim"), val("ui"))) {
      r->send(200, "text/html",
              "<meta name=viewport content='width=device-width'><body style='font:18px Georgia;"
              "background:#2a1a10;color:#f2e6c9;padding:24px'>Saved. The radio is restarting &mdash; "
              "rejoin your home WiFi and open <b>http://philco.local</b>.");
      pendingRestart = true;
    } else {
      r->send(400, "text/plain", "WiFi network name is required");
    }
  }).setFilter(ON_AP_FILTER);
  server.serveStatic("/setup.html", LittleFS, "/setup.html").setFilter(ON_AP_FILTER);
  // Anything else on the setup network (phones probing for internet) gets the setup page.
  server.on("/*", HTTP_ANY, [](AsyncWebServerRequest* r) { r->redirect(setupUrl()); })
      .setFilter(ON_AP_FILTER);
}

void begin(const char* password) {
  cmdQueue = xQueueCreate(16, sizeof(WebCmd));
  pendingLock = xSemaphoreCreateMutex();
  registerSetupRoutes();
  uiPassword = password;
  sessionToken = newToken();

  // The WebSocket can't do HTTP basic auth reliably on phones, so the page fetches a
  // session token (behind basic auth) and passes it as ?t= when opening the socket.
  ws.handleHandshake([](AsyncWebServerRequest* r) {
    return r->hasParam("t") && r->getParam("t")->value() == sessionToken;
  });
  ws.onEvent(onWsEvent);
  server.addHandler(&ws);

  server.on("/api/token", HTTP_GET, [](AsyncWebServerRequest* r) {
    r->send(200, "application/json", "{\"token\":\"" + sessionToken + "\"}");
  }).setAuthentication("philco", uiPassword.c_str());

  server.on("/api/state", HTTP_GET, [](AsyncWebServerRequest* r) {
    r->send(200, "application/json", stateJson());
  }).setAuthentication("philco", uiPassword.c_str());

  server.on("/api/stations", HTTP_GET, [](AsyncWebServerRequest* r) {
    r->send(200, "application/json", radio::stationsJson());
  }).setAuthentication("philco", uiPassword.c_str());

  auto* saveHandler = new AsyncCallbackJsonWebHandler(
      "/api/stations", [](AsyncWebServerRequest* r, JsonVariant& json) {
        String body;
        serializeJson(json, body);
        xSemaphoreTake(pendingLock, portMAX_DELAY);
        pendingStations = body;
        xSemaphoreGive(pendingLock);
        r->send(202, "application/json", "{\"ok\":true}");
      });
  saveHandler->setMethod(HTTP_POST);
  saveHandler->setMaxContentLength(32768);
  saveHandler->setAuthentication("philco", uiPassword.c_str());
  server.addHandler(saveHandler);

  server.on("/api/restart", HTTP_POST, [](AsyncWebServerRequest* r) {
    pendingRestart = true;
    r->send(202, "application/json", "{\"ok\":true}");
  }).setAuthentication("philco", uiPassword.c_str());

  // The WiiM fetches the static clip itself, so it must be reachable without a password.
  server.serveStatic("/static.wav", LittleFS, "/static.wav");
  server.serveStatic("/", LittleFS, "/")
      .setDefaultFile("index.html")
      .setAuthentication("philco", uiPassword.c_str());

  server.onNotFound([](AsyncWebServerRequest* r) { r->send(404, "text/plain", "Not found"); });
  server.begin();
}

void loop(uint32_t now) {
  WebCmd c;
  while (xQueueReceive(cmdQueue, &c, 0) == pdTRUE) handleCommand(c.json);

  String stationsBody;
  xSemaphoreTake(pendingLock, portMAX_DELAY);
  if (!pendingStations.isEmpty()) {
    stationsBody = pendingStations;
    pendingStations = "";
  }
  xSemaphoreGive(pendingLock);
  if (!stationsBody.isEmpty()) {
    bool ok = radio::saveStations(stationsBody);
    ws.textAll(ok ? "{\"type\":\"stationsSaved\",\"ok\":true}"
                  : "{\"type\":\"stationsSaved\",\"ok\":false}");
  }

  if (pendingWifiReset) {
    netcfg::clearWifi();
    pendingRestart = true;
  }
  if (pendingRestart) {
    delay(300);
    ESP.restart();
  }

  static uint32_t lastPush = 0;
  if (now - lastPush >= 100 && stateDirtyForBroadcast()) {
    lastPush = now;
    if (ws.count()) ws.textAll(stateJson());
  }
  static uint32_t lastCleanup = 0;
  if (now - lastCleanup > 2000) {
    lastCleanup = now;
    ws.cleanupClients();
  }
}

}  // namespace web
