// Philco Radio Refit — ESP32-S3 controller
// See README.md and the project plan for the overall design.
#include <Arduino.h>
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <Wire.h>

#include "app_state.h"
#include "audio_fx.h"
#include "commands.h"
#include "config.h"
#include "dial.h"
#include "fw_update.h"
#include "inputs.h"
#include "lights.h"
#include "net_task.h"
#include "netconfig.h"
#include "power.h"
#include "radio.h"
#include "selftest.h"
#include "sked_update.h"
#include "stream_health.h"
#include "wake.h"
#include "web.h"

using philco::Band;
using philco::ButtonEvent;

static bool trebleTurnedWhileHeld = false;
static bool everConnected = false;
static uint32_t offlineSince = 0;
// Open the "Philco-Setup" network after this long without the home network. Shorter if we
// haven't connected since power-up (wrong password, new router); longer after a dropout, so
// a router reboot doesn't put the radio into setup mode.
constexpr uint32_t SETUP_AFTER_BOOT_MS = 45UL * 1000;
constexpr uint32_t SETUP_AFTER_DROPOUT_MS = 10UL * 60 * 1000;

// ---------------------------------------------------------------- front panel

static void handleBandButton(Band b, ButtonEvent e) {
  if (e == ButtonEvent::Tap) {
    if (!state.power) cmd::setPower(true);
    if (state.source == Source::Radio && state.band == b) radio::nextFavorite();
    else radio::selectBand(b);
  } else if (e == ButtonEvent::Hold && state.source == Source::Radio && state.band == b) {
    radio::toggleFavorite();
  }
}

static void handleInputs(const InputEvents& ev) {
  auto btn = [&](Btn b) { return ev.btn[static_cast<int>(b)]; };

  // Power
  if (btn(Btn::Power) == ButtonEvent::Tap) cmd::setPower(!state.power);
  if (btn(Btn::Power) == ButtonEvent::Hold) ESP.restart();  // hold 10 s

  // Band buttons
  handleBandButton(Band::AM, btn(Btn::AM));
  handleBandButton(Band::SW, btn(Btn::SW));
  handleBandButton(Band::FM, btn(Btn::FM));

  // Phono: tap = turntable, hold 2 s = My music (USB; network library from the app)
  if (btn(Btn::Phono) == ButtonEvent::Tap) cmd::selectSource(Source::Phono);
  if (btn(Btn::Phono) == ButtonEvent::Hold) cmd::selectSource(Source::Usb);

  // Volume knob
  if (ev.knob[(int)Knob::Volume]) {
    if (!state.power) cmd::setPower(true);
    cmd::setVolume(state.volume + ev.knob[(int)Knob::Volume] * 2);
  }
  if (btn(Btn::VolPush) == ButtonEvent::Tap) cmd::setMute(!state.muted);
  if (btn(Btn::VolPush) == ButtonEvent::Hold) cmd::startPairing();  // hold 3 s

  if (!state.power) return;  // tone and tuning only while on

  // Treble knob: turn = treble; hold push + turn = choose profile; tap = reset to profile
  int tr = ev.knob[(int)Knob::Treble];
  if (tr) {
    if (inputs::isDown(Btn::TrebPush)) {
      trebleTurnedWhileHeld = true;
      int n = (int)profiles.size();
      cmd::selectProfile(((int)state.profile + (tr > 0 ? 1 : -1) + n) % n);
    } else {
      cmd::setTreble(state.treble + tr);
    }
  }
  if (btn(Btn::TrebPush) == ButtonEvent::Tap) {
    if (trebleTurnedWhileHeld) trebleTurnedWhileHeld = false;
    else cmd::setTreble(profiles[state.profile].treble);
  }

  // Bass knob
  if (int bs = ev.knob[(int)Knob::Bass]) cmd::setBass(state.bass + bs);
  if (btn(Btn::BassPush) == ButtonEvent::Tap) cmd::setBass(profiles[state.profile].bass);

  // Tuning knob: radio = tune; Bluetooth/USB/network/internet = track skip
  int tu = ev.knob[(int)Knob::Tune];
  if (tu) {
    if (state.source == Source::Radio) radio::tuneBy(tu);
    else if (state.source != Source::Phono) cmd::trackSkip(tu);
  }
  if (btn(Btn::TunePush) == ButtonEvent::Tap && state.source == Source::Radio) radio::nextStation(+1);

  // Drawer: opening switches to Phono. Closing does nothing (the shelf stays level).
  if (ev.drawerOpened) cmd::selectSource(Source::Phono);
}

// ---------------------------------------------------------------- amp status

static void followAmp() {
  WiimStatus s = net::lastStatus();
  static bool lastValid = false;
  if (s.valid != lastValid) {
    lastValid = s.valid;
    touchState(false);
  }
  if (!s.valid || !state.power) return;

  // Volume changed from a phone's buttons or the WiiM app: follow it, but give our own
  // changes 2.5 s to land first (polls can be up to a second stale).
  // While an effect shapes the volume (static level, fades, alarm ramp) the amp's volume
  // differs from ours on purpose, so only follow it when nothing is shaping it.
  static int lastSent = -1;
  static uint32_t localVolAt = 0;
  if (fx::sentVolume() != lastSent) {
    lastSent = fx::sentVolume();
    localVolAt = millis();
  }
  if (!fx::shaping() && fx::sentVolume() >= 0 && s.volume != fx::sentVolume() && millis() - localVolAt > 2500) {
    state.volume = s.volume;
    touchState();
  }

  // Bluetooth auto-switch: a phone started playing. VERIFY mode number on the bench.
  if (s.mode == 41 && state.source != Source::Bluetooth && s.status == "play") {
    state.source = Source::Bluetooth;
    if (state.pairing) state.pairing = false;
    touchState();
  }

  String np = s.title;
  if (!s.artist.isEmpty()) np = s.artist + " — " + s.title;
  if (np != state.nowPlaying) {
    state.nowPlaying = np;
    touchState(false);
  }
}

// ---------------------------------------------------------------- setup / loop

static void startNetwork() {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(MDNS_NAME);
  WiFi.setAutoReconnect(true);
  if (netcfg::hasWifi()) WiFi.begin(netcfg::ssid().c_str(), netcfg::password().c_str());
}

static void onWifiUp() {
  static bool servicesStarted = false;
  if (servicesStarted) return;
  servicesStarted = true;
  configTime(0, 0, NTP_SERVER);  // UTC; SW schedules are in UTC
  MDNS.begin(MDNS_NAME);
  MDNS.addService("http", "tcp", 80);
  ArduinoOTA.setHostname(MDNS_NAME);
  ArduinoOTA.setPassword(netcfg::uiPassword().c_str());
  ArduinoOTA.onStart([] { dial::park(); });
  // configTime() resets TZ to UTC; the alarm needs local time.
  wake::applyTimeZone();
  ArduinoOTA.begin();
  log_i("Online at http://%s.local (%s)", MDNS_NAME, WiFi.localIP().toString().c_str());
}

void setup() {
  Serial.begin(115200);
  power::begin();  // relays to a safe state first
  if (!LittleFS.begin(true)) log_e("LittleFS mount failed");
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);

  netcfg::load();
  stateLoad();
  profilesLoad();
  inputs::begin();
  lights::begin();
  dial::begin();
  net::begin(netcfg::wiimHost().c_str());
  radio::begin();
  sked::begin();
  streams::begin();
  fwupdate::begin();
  wake::begin();
  startNetwork();
  if (!netcfg::hasWifi()) netcfg::startSetupPortal();
  web::begin(netcfg::uiPassword().c_str());
  offlineSince = millis();

  // Restore the last power state.
  if (state.power) {
    state.power = false;
    cmd::setPower(true);
  } else {
    dial::home();
  }
}

void loop() {
  uint32_t now = millis();

  bool up = WiFi.status() == WL_CONNECTED;
  if (up) {
    everConnected = true;
    offlineSince = 0;
    if (netcfg::inSetupPortal() && netcfg::hasWifi()) netcfg::stopSetupPortal();
    onWifiUp();
    ArduinoOTA.handle();
  } else {
    if (!offlineSince) offlineSince = now ? now : 1;
    uint32_t limit = everConnected ? SETUP_AFTER_DROPOUT_MS : SETUP_AFTER_BOOT_MS;
    // The home network keeps being retried in the background while the setup network is open.
    if (!netcfg::inSetupPortal() && now - offlineSince > limit) netcfg::startSetupPortal();
  }
  netcfg::loopSetupPortal();
  bool netOk = up && net::lastStatus().valid;
  if (netOk != state.netOk) {
    state.netOk = netOk;
    touchState(false);
  }

  InputEvents ev;
  inputs::poll(now, ev);
  if (selftest::active()) selftest::loop(now, ev);  // bench test: report, don't act
  else if (!fwupdate::installing()) handleInputs(ev);

  if (state.pairing && now - state.pairingSince > PAIRING_TIMEOUT_MS) cmd::cancelPairing();
  if (state.sleepAt && (int32_t)(now - state.sleepAt) >= 0) cmd::setPower(false);

  radio::update(now);
  sked::loop(now);
  streams::loop(now);
  fwupdate::loop(now);
  wake::loop(now);
  fx::loop(now);
  followAmp();
  power::update(now);
  lights::render(now);
  web::loop(now);
  stateSaveIfDue(now);

  delay(2);  // ~500 Hz loop; the dial motor runs in its own task
}
