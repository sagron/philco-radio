#include "selftest.h"
#include "lights.h"
#include "ir.h"

#include <WiFi.h>
#include <esp_system.h>

#include "app_state.h"
#include "commands.h"
#include "config.h"
#include "dial.h"
#include "net_task.h"
#include "panel.h"
#include "power.h"
#include "netlink.h"

namespace selftest {

static bool on = false;
static uint32_t lastActivity = 0;
static int32_t knobTotal[KNOB_COUNT] = {0};
static int potLevel[KNOB_COUNT] = {-1, -1, -1, -1};  // sliders: the last level 0..1000 (-1: not moved yet)
static uint16_t presses[BTN_COUNT] = {0};
static uint16_t drawerChanges = 0;
static Leds ledMode = Leds::Off;
static bool outlet = false, sub = false;
static String lastEvent;
static constexpr uint32_t IDLE_END_MS = 10UL * 60 * 1000;

static const char* const KNOB_NAMES[KNOB_COUNT] = {"Upper-left knob", "Lower-left knob", "Upper-right knob",
                                                   "Lower-right knob"};
static String btnName(int b) {
  static const char* const PUSH[KNOB_COUNT] = {"Upper-left knob push", "Lower-left knob push", "Upper-right knob push",
                                               "Lower-right knob push"};
  return b < KEY_COUNT ? "Key " + String(b + 1) : String(PUSH[b - KEY_COUNT]);
}

bool active() { return on; }
Leds leds() { return ledMode; }

void start() {
  if (on) return;
  if (state.power) cmd::setPower(false);  // the test drives the relays itself
  on = true;
  lastActivity = millis();
  memset(knobTotal, 0, sizeof knobTotal);
  memset(presses, 0, sizeof presses);
  drawerChanges = 0;
  ledMode = Leds::Off;
  outlet = sub = false;
  power::testRelays(false, false);
  net::setPolling(true);  // so the amp check works with the radio off
  lastEvent = "Test started";
  touchState(false);
}

void stop() {
  if (!on) return;
  on = false;
  ledMode = Leds::Off;
  power::releaseTest();
  net::setPolling(state.power);
  dial::home();  // put the pointer back where the radio expects it
  touchState(false);
}

void loop(uint32_t now, const InputEvents& ev) {
  if (!on) return;
  if (now - lastActivity > IDLE_END_MS) {
    stop();
    return;
  }
  bool any = false;
  for (int k = 0; k < KNOB_COUNT; k++)
    if (ev.knob[k]) {
      knobTotal[k] += ev.knob[k];
      lastEvent = String(KNOB_NAMES[k]) + (ev.knob[k] > 0 ? " clockwise" : " anticlockwise");
      any = true;
    }
  for (int k = 0; k < KNOB_COUNT; k++)
    if (ev.pot[k] >= 0) {
      potLevel[k] = ev.pot[k];
      lastEvent = String(KNOB_NAMES[k]) + " at " + ev.pot[k];
      any = true;
    }
  for (int b = 0; b < BTN_COUNT; b++)
    if (ev.btn[b] == shantyman::ButtonEvent::Tap || ev.btn[b] == shantyman::ButtonEvent::Hold) {
      presses[b]++;
      lastEvent = btnName(b) + (ev.btn[b] == shantyman::ButtonEvent::Hold ? " held" : " pressed");
      any = true;
    }
  if (ev.drawerOpened || ev.drawerClosed) {
    drawerChanges++;
    lastEvent = ev.drawerOpened ? "Drawer opened" : "Drawer closed";
    any = true;
  }
  // Live switch states change without events (held buttons, home switch): push ~4x a second.
  static uint32_t lastPush = 0;
  if (any || now - lastPush > 250) {
    lastPush = now;
    touchState(false);
  }
}

void command(JsonVariantConst d) {
  lastActivity = millis();
  const char* a = d["action"] | "";
  if (!strcmp(a, "start")) start();
  else if (!strcmp(a, "stop")) stop();
  if (!on) return;
  if (!strcmp(a, "leds")) {
    static const char* const names[] = {"off", "white", "red", "green", "blue", "sw", "am", "chase"};
    const char* m = d["mode"] | "off";
    for (int i = 0; i < 8; i++)
      if (!strcmp(m, names[i])) ledMode = (Leds)i;
  } else if (!strcmp(a, "relay")) {
    const char* which = d["which"] | "";
    bool v = d["on"] | false;
    if (!strcmp(which, "outlet")) outlet = v;
    else if (!strcmp(which, "sub")) sub = v;
    power::testRelays(outlet, sub);
  } else if (!strcmp(a, "dial")) {
    const char* to = d["to"] | "";
    if (!strcmp(to, "home")) dial::home();
    else if (!strcmp(to, "end")) dial::moveToStep(DIAL_TRAVEL_STEPS);
    else if (!strcmp(to, "middle")) dial::moveToStep(DIAL_TRAVEL_STEPS / 2);
    else if (!strcmp(to, "start")) dial::moveToStep(0);
  } else if (!strcmp(a, "reset")) {
    memset(knobTotal, 0, sizeof knobTotal);
    memset(presses, 0, sizeof presses);
    drawerChanges = 0;
  }
  touchState(false);
}

static const char* resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout (power supply dipped)";
    default: return "other";
  }
}

void addStatus(JsonObject o) {
  o["active"] = on;
  o["keyCount"] = panel::map().keyCount;
  o["fw"] = FW_VERSION;
  o["mcp"] = inputs::ok();
  o["ina"] = power::inaPresent();
  o["mA"] = (int)power::currentMa();
  o["spinning"] = power::turntableRunning();
  o["rssi"] = WiFi.RSSI();
  o["ip"] = netlink::ip().toString();
  o["link"] = netlink::kind();
  o["heap"] = (uint32_t)(ESP.getFreeHeap() / 1024);
  o["psram"] = (uint32_t)(ESP.getFreePsram() / 1024);
  o["uptime"] = (uint32_t)(millis() / 1000);
  o["reset"] = resetReason();
  o["amp"] = net::lastStatus().valid;
  o["internet"] = net::internetOk();
  if (!on) return;
  JsonArray k = o["knobs"].to<JsonArray>();
  for (int i = 0; i < KNOB_COUNT; i++) k.add(knobTotal[i]);
  JsonArray pl = o["pots"].to<JsonArray>();  // a slider's level, or null for other knobs
  for (int i = 0; i < KNOB_COUNT; i++) {
    if (inputs::isPot(i)) pl.add(potLevel[i]);
    else pl.add(nullptr);
  }
  JsonArray b = o["buttons"].to<JsonArray>();
  JsonArray p = o["presses"].to<JsonArray>();
  for (int i = 0; i < BTN_COUNT; i++) {
    b.add(inputs::isDown(i));
    p.add(presses[i]);
  }
  o["drawer"] = inputs::drawerOpen();
  o["drawerChanges"] = drawerChanges;
  o["home"] = inputs::homeSwitchClosed();
  o["homed"] = dial::homed();
  o["dialPos"] = dial::position();
  o["dialMoving"] = dial::moving();
  o["leds"] = (int)ledMode;
  o["outlet"] = outlet;
  o["sub"] = sub;
  o["event"] = lastEvent;
  if (ir::fitted()) { o["irPin"] = ir::pin(); o["irCode"] = ir::lastCode(); }
  lights::linesJson(o["lines"].to<JsonArray>());
}

}  // namespace selftest
