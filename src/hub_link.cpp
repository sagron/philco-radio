#include "hub_link.h"

#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <WiFi.h>

#include <string>

#include "config.h"
#include "link_proto.h"
#include "netconfig.h"
#include "web.h"

namespace hub {

static HardwareSerial port(1);
static SemaphoreHandle_t txLock;
static QueueHandle_t reqQueue;  // String* of request JSON, for the worker task
static volatile uint32_t lastHeard = 0;
static volatile bool everHeard = false;
static bool renamed = false;

bool alive() { return everHeard && millis() - lastHeard < 10000; }

static void sendLine(const std::string& json) {
  std::string line = philco::linkEncode(json);
  xSemaphoreTake(txLock, portMAX_DELAY);
  port.write((const uint8_t*)line.data(), line.size());
  xSemaphoreGive(txLock);
}

void sendState(const String& js) {
  if (!alive()) return;
  std::string m = "{\"t\":\"state\",\"d\":";
  m += js.c_str();
  m += "}";
  sendLine(m);
}

void sendMusic(const char* js) {
  if (!alive()) return;
  std::string m = "{\"t\":\"music\",\"d\":";
  m += js;
  m += "}";
  sendLine(m);
}

// The hub answers as music.local (or the chosen name); this radio steps aside to
// <name>-controller.local while the hub is around, and takes the name back if it goes quiet.
static void setName(bool hubHere) {
  if (hubHere == renamed) return;
  renamed = hubHere;
  String n = netcfg::hostName() + (hubHere ? "-controller" : "");
  MDNS.end();
  MDNS.begin(n.c_str());
  MDNS.addService("http", "tcp", 80);
  log_i("hub link: mDNS name now %s.local", n.c_str());
}

static void onHello() {
  JsonDocument d;
  d["t"] = "cfg";
  d["ssid"] = netcfg::ssid();
  d["pass"] = netcfg::password();
  d["host"] = netcfg::hostName();
  d["ip"] = WiFi.localIP().toString();
  d["v"] = FW_VERSION;
  std::string out;
  serializeJson(d, out);
  sendLine(out);
  setName(true);
}

// An /api request from the hub, answered by our own web server over loopback, so the hub needs
// no copy of the API: it checks who's asking, we check what that role may reach.
static void serveRequest(const String& text) {
  JsonDocument q;
  if (deserializeJson(q, text)) return;
  uint32_t id = q["id"] | 0;
  philco::Role role;
  if (!philco::roleFromName(q["r"] | "", role)) role = philco::Role::Guest;
  String method = q["m"] | "GET", path = q["p"] | "/";
  JsonDocument a;
  a["t"] = "res";
  a["id"] = id;
  if (!philco::requestAllowed(role, method.c_str(), path.c_str())) {
    a["s"] = 403;
    a["ct"] = "application/json";
    a["b"] = "{\"error\":\"not allowed\"}";
  } else {
    if (role == philco::Role::Guest)  // guest pages reach the library and station list with the guest session
      path += String(path.indexOf('?') >= 0 ? "&" : "?") + "t=" + web::guestToken();
    HTTPClient http;
    http.setTimeout(20000);
    http.begin("http://127.0.0.1" + path);
    if (role != philco::Role::Guest) http.setAuthorization("philco", web::password().c_str());
    String ct = q["ct"] | "";
    if (ct.length()) http.addHeader("Content-Type", ct);
    const char* hk[] = {"Content-Type"};
    http.collectHeaders(hk, 1);
    String body = q["b"] | "";
    int code = http.sendRequest(method.c_str(), body);
    a["s"] = code > 0 ? code : 502;
    a["ct"] = http.header("Content-Type").length() ? http.header("Content-Type") : String("application/json");
    a["b"] = code > 0 ? http.getString() : String("{\"error\":\"radio didn't answer\"}");
    http.end();
  }
  std::string out;
  serializeJson(a, out);
  sendLine(out);
}

static void handleLine(const std::string& json) {
  lastHeard = millis();
  everHeard = true;
  JsonDocument d;
  if (deserializeJson(d, json)) return;
  const char* t = d["t"] | "";
  if (!strcmp(t, "hello")) onHello();
  else if (!strcmp(t, "ping")) {}
  else if (!strcmp(t, "cmd")) {
    philco::Role role;
    if (!philco::roleFromName(d["r"] | "", role)) role = philco::Role::Guest;
    std::string c;
    serializeJson(d["c"], c);
    web::enqueueCommand(c.c_str(), (uint8_t)role);
  } else if (!strcmp(t, "req")) {
    String* s = new String(json.c_str());
    if (xQueueSend(reqQueue, &s, 0) != pdTRUE) delete s;
  }
}

static void readTask(void*) {
  std::string line;
  line.reserve(4096);
  for (;;) {
    while (port.available()) {
      char c = (char)port.read();
      if (c == '\n') {
        std::string json;
        if (philco::linkDecode(line, json)) handleLine(json);
        line.clear();
      } else if (line.size() < 200000) {
        line += c;
      } else {
        line.clear();  // runaway line: drop it
      }
    }
    if (renamed && !alive()) setName(false);
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

static void reqTask(void*) {
  String* s;
  for (;;) {
    if (xQueueReceive(reqQueue, &s, portMAX_DELAY) == pdTRUE) {
      serveRequest(*s);
      delete s;
    }
  }
}

void begin() {
  txLock = xSemaphoreCreateMutex();
  reqQueue = xQueueCreate(8, sizeof(String*));
  port.setRxBufferSize(32768);
  port.setTxBufferSize(32768);
  port.begin(HUB_BAUD, SERIAL_8N1, PIN_HUB_RX, PIN_HUB_TX);
  xTaskCreatePinnedToCore(readTask, "hubrx", 8192, nullptr, 2, nullptr, 0);
  xTaskCreatePinnedToCore(reqTask, "hubreq", 12288, nullptr, 1, nullptr, 0);
}

}  // namespace hub
