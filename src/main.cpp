// Shantyman — ESP32-P4 controller
// See README.md and the project plan for the overall design.
#include "wxalerts.h"
#include "wxwatch.h"
#include "overrides.h"
#include <Arduino.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <Wire.h>

#include "announce.h"
#include "app_state.h"
#include "audio_fx.h"
#include "commands.h"
#include "config.h"
#include "dial.h"
#include "downloads.h"
#include "fw_update.h"
#include "inputs.h"
#include "knobs.h"
#include "lights.h"
#include "music_in.h"
#include "guest_links.h"
#include "library.h"
#include "secure/accounts.h"
#include "secure/secure.h"
#include "cloud.h"
#include "ha.h"
#include "ha_links.h"
#include "light_scenes.h"
#include "moods.h"
#include "logbuf.h"
#include "rollback.h"
#include "net_task.h"
#include "panel.h"
#include "netconfig.h"
#include "power.h"
#include "radio.h"
#include "c6_update.h"
#include "selftest.h"
#include "sked_update.h"
#include "settings.h"
#include "storage.h"
#include "local_stations.h"
#include "weather.h"
#include "stream_health.h"
#include "wake.h"
#include "cast.h"
#include "web.h"
#include "ir.h"
#include "tuner.h"
#include "netlink.h"
#include "mem.h"
#include "board_audio.h"
#include "outage.h"

// The main task runs every module's start-up, makes the HTTPS certificate on the first connection
// and carries out the app's commands: 16 KB, not the framework's 8 KB.
SET_LOOP_TASK_STACK_SIZE(12 * 1024);  // about 3 KB used at its deepest; mem::checkStacks watches it

static bool everConnected = false;
static uint32_t offlineSince = 0;
// Open the "Shantyman-Setup" network after this long without the home network. Shorter if we
// haven't connected since power-up (wrong password, new router); longer after a dropout, so
// a router reboot doesn't put the radio into setup mode.
constexpr uint32_t SETUP_AFTER_BOOT_MS = 45UL * 1000;
constexpr uint32_t SETUP_AFTER_DROPOUT_MS = 10UL * 60 * 1000;

// ---------------------------------------------------------------- front panel
// What each button and knob does lives in panel.cpp (configurable from the app).

// ---------------------------------------------------------------- amp status

// Music played straight to the WiiM (Google Cast, Alexa, AirPlay, Spotify…): follow it as the
// streaming source, turn on for it if allowed, and off again a while after it stops if that's
// why the radio came on. Picking a source on the radio takes over (commands.cpp).
static void followCasts(const WiimStatus& s) {
  using shantyman::Cast;
  net::setIdleWatch(state.castWake && !state.power);
  static int lastMode = -1;
  static String lastVendor;
  if (s.valid && (s.mode != lastMode || s.vendor != lastVendor)) {  // for the bench check of mode numbers
    lastMode = s.mode;
    lastVendor = s.vendor;
    log_i("amp: mode %d vendor '%s' (%s)", s.mode, s.vendor.c_str(), shantyman::castLabel(shantyman::castKind(s.mode, s.vendor.c_str())));
  }
  if (!s.valid) return;
  Cast k = shantyman::castKind(s.mode, s.vendor.c_str());
  bool playing = s.status == "play" || s.status == "load";
  // A DLNA push while the radio is already on its network source is the radio's own library.
  if (k == Cast::Dlna && state.power && state.source == Source::Network && state.castFrom.isEmpty()) k = Cast::None;
  static uint32_t quietSince = 0, offAt = 0;
  static bool wasOn = false;
  if (wasOn && !state.power) offAt = millis();  // just turned off: the WiiM is being told to stop
  wasOn = state.power;
  if (k != Cast::None && playing) {
    quietSince = 0;
    bool settling = offAt && millis() - offAt < 10000;  // don't wake on a status from before the stop
    if (state.power || (state.castWake && !settling)) cmd::castStarted(shantyman::castLabel(k), state.castWake && !settling);
    return;
  }
  if (k == Cast::None) cmd::castEnded();  // the WiiM moved on to something of the radio's
  // Paused or stopped: if the radio only came on for this, turn it off after a while.
  if (state.power && state.castWoke) {
    if (!quietSince) quietSince = millis();
    if (millis() - quietSince > (uint32_t)state.castOffMin * 60000UL) {
      log_i("cast: quiet for %u min, turning off", state.castOffMin);
      announce::Quiet q;
      cmd::setPower(false);
      quietSince = 0;
    }
  } else {
    quietSince = 0;
  }
}

static void followAmp() {
  WiimStatus s = net::lastStatus();
  followCasts(s);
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

  // Between stations the WiiM plays the radio's static and names the file as the track; a station
  // that sends no song names makes it name the stream's address instead. Neither is a song, so the
  // screens show the station (or nothing between stations) instead of "static.wav" or a URL.
  if (s.title.indexOf("static.wav") >= 0) { s.title = ""; s.artist = ""; s.album = ""; s.art = ""; }
  if (s.title.startsWith("http://") || s.title.startsWith("https://")) s.title = "";
  if (s.artist.startsWith("http://") || s.artist.startsWith("https://")) s.artist = "";
  String np = s.title;
  if (!s.artist.isEmpty()) np = s.artist + " — " + s.title;
  // Over the air the WiiM only hears its line input; the song comes from RDS then (radio.cpp).
  bool rdsOwns = state.npFromRds && state.source == Source::Radio;
  if (!rdsOwns && (np != state.nowPlaying || s.album != state.npAlbum || s.art != state.npArt)) {
    state.nowPlaying = np;
    state.npTitle = s.title;
    state.npArtist = s.artist;
    state.npAlbum = s.album;
    state.npArt = s.art;
    touchState(false);
  }

  // Track progress. Displays run the clock between updates, so only send a new status when
  // playback starts/stops, the length changes, or the position jumps (a seek, a new track).
  static uint32_t posAt = 0;
  bool playing = s.status == "play";
  uint32_t expect = state.npPosMs + (state.npPlaying ? millis() - posAt : 0);
  bool jumped = s.posMs + 2500 < expect || s.posMs > expect + 2500;
  if (playing != state.npPlaying || s.durMs != state.npDurMs || jumped) {
    state.npPlaying = playing;
    state.npDurMs = s.durMs;
    state.npPosMs = s.posMs;
    posAt = millis();
    touchState(false);
  }
}

// ---------------------------------------------------------------- setup / loop

static void startNetwork() {
  // The name the router shows and its DNS answers to. Before mode(): the framework hands it to the
  // Wi-Fi link when that starts, and a name set later isn't sent (the router saw "esp32p4-xxxxxx").
  WiFi.setHostname(netcfg::deviceName().c_str());
  WiFi.mode(WIFI_STA);
  netlink::prepareWifi();
  WiFi.setAutoReconnect(true);
  if (netcfg::hasWifi()) WiFi.begin(netcfg::ssid().c_str(), netcfg::password().c_str());
  // The Ethernet port, used instead of Wi-Fi whenever a cable is in. It shares GPIO 35 with BOOT, so
  // with a saved Wi-Fi network it waits until the recovery window below has closed.
  netlink::begin(!netcfg::hasWifi());
}

static void onWifiUp() {
  c6update::startOnce();  // the Wi-Fi co-processor's firmware, if this build expects a newer one
  static bool servicesStarted = false;
  if (servicesStarted) return;
  servicesStarted = true;
  configTime(0, 0, NTP_SERVER);  // UTC; SW schedules are in UTC
  netcfg::startMdns();
  // No ports but 443: laptop uploads go to https://<name>/api/update (see platformio.ini).
  // configTime() resets TZ to UTC; the alarm needs local time.
  wake::applyTimeZone();
  secure::begin();  // HTTPS front end on 443
  log_event("Online at http://%s.local (%s)", netcfg::hostName().c_str(), netlink::ip().toString().c_str());
}

// Admin password recovery: within 2 minutes of power-on, hold the board's BOOT button — or press
// in the Volume and Tuning knobs together — for 10 s. (Not BOOT while switching on: that starts the
// chip's own download mode.) It also lets the setup network open if the radio can't reach the home
// Wi-Fi (e.g. a new router). The knob pair is fixed rather than mapped in the app so a control-map
// change can never lock you out, and two knobs held for 10 s won't happen by accident.
static bool recoveryHeld = false;
static bool recoveryPressed() {
  // BOOT shares GPIO 35 with Ethernet: once the port runs, only the knob pair counts.
  if (PIN_RECOVERY_BTN >= 0 && !netlink::portOn() && digitalRead(PIN_RECOVERY_BTN) == LOW) return true;
  return inputs::ok() && inputs::isDown(pushBtn(0)) && inputs::isDown(pushBtn(KNOB_COUNT - 1));
}
static void recoveryButton(uint32_t now) {
  if (now > 130000) return;
  static uint32_t downSince = 0;
  static bool done = false;
  if (done) return;
  if (recoveryPressed()) {
    if (!downSince) downSince = now ? now : 1;
    if (now - downSince >= 10000) {
      done = true;
      recoveryHeld = true;
      secure::startRecovery();
    }
  } else downSince = 0;
}

void setup() {
  mem::watchFailures();  // every allocation that fails is logged, from here on
  mem::tlsInPsram();     // before any encrypted connection: the chip's own RAM stays for the Wi-Fi link
  mem::bigAllocsInPsram();  // and the network's packet buffers with it
  Serial.setRxBufferSize(4096);  // room for a whole block of a co-processor update sent over USB
  Serial.begin(115200);
  logbuf::begin();
  rollback::begin();  // a new version that keeps failing to start goes back to the previous one
  if (PIN_RECOVERY_BTN >= 0) pinMode(PIN_RECOVERY_BTN, INPUT_PULLUP);
  power::begin();  // relays to a safe state first
  boardaudio::begin();  // the board's own speaker amp held off
  if (!LittleFS.begin(true)) log_e("LittleFS mount failed");
  storage::begin();    // the SD card, or the radio's extras space: downloaded voices
  settings::begin();   // before anything reads its settings: puts files back after a USB flash, runs format steps
  downloads::begin();
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);

  netcfg::load();
  stateLoad();
  profilesLoad();
  inputs::begin();
  tuner::begin();  // Stage 2 receiver, if fitted (sets the input relay to the turntable either way)
  wxwatch::begin();  // the second, weather-watching receiver, if fitted
  outage::begin();   // the cabinet battery: started during a power cut, it's on battery from here
  knobs::begin();
  panel::begin();
  inputs::configure(panel::map());  // where each control is wired (from the app)
  ir::begin(panel::map().irPin);    // an IR remote's receiver, if one is fitted
  ovr::begin();
  wxalerts::begin();
  scenes::begin();
  moods::begin();
  lights::begin();
  music::begin();
  library::begin();
  dial::begin();
  net::begin(netcfg::wiimHost().c_str());
  radio::begin();
  sked::begin();
  local::begin();
  streams::begin();
  fwupdate::begin();
  wake::begin();
  startNetwork();
  ha::begin();
  halinks::begin();
  cloud::begin();
  if (!netcfg::hasWifi()) netcfg::startSetupPortal();
  // Before the pages and the HTTPS front end, which check guest codes, accounts and sign-ins, and
  // before anything can change and save them: in that order (a guest's sign-in stays only while its link does).
  guestlinks::load();
  accounts::load();
  web::begin(netcfg::uiPassword().c_str());
  offlineSince = millis();

  // Restore the last power state.
  if (state.power) {
    state.power = false;
    announce::Quiet q;
    cmd::setPower(true);
  } else {
    dial::home();
  }
}

void loop() {
  uint32_t now = millis();
  mem::checkStacks(now);  // a task running short of stack is logged (once a minute, cheap)
  c6update::serialLoop();  // a co-processor update sent over USB (pio run -t update_c6)

  netlink::loop();
  bool up = netlink::up();
  if (up) {
    everConnected = true;
    offlineSince = 0;
    if (netcfg::inSetupPortal() && netcfg::hasWifi() && !netcfg::portalHeld()) netcfg::stopSetupPortal();
    onWifiUp();
    if (netcfg::takeNameChanged()) {  // the radio was renamed and the network name follows it
      netcfg::startMdns();
      secure::reloadCertificate();  // a self-signed certificate names <name>.local
      touchState(false);
    }
    // A new DHCP address (at a restart or while running): new self-signed certificate for it,
    // "find my radio" reports it at once, and a notice for the admin (bookmarks, printed guest cards).
    static uint32_t ipCheck = 0;
    if (now - ipCheck > 5000) {
      ipCheck = now;
      static String seen;
      String ip = netlink::ip().toString();
      if (ip != seen && ip != "0.0.0.0") {
        bool running = seen.length() > 0;
        seen = ip;
        if (netcfg::noteIp(ip)) {
          log_w("The radio's address changed to %s", ip.c_str());
          touchState(false);
        }
        if (running) secure::reloadCertificate();  // the server restarts with a certificate for the new address
      }
    }
  } else {
    if (!offlineSince) offlineSince = now ? now : 1;
    uint32_t limit = everConnected ? SETUP_AFTER_DROPOUT_MS : SETUP_AFTER_BOOT_MS;
    // The home network keeps being retried in the background while the setup network is open.
    // The setup network is open (no password) and can change the Wi-Fi, so a radio
    // that has been set up opens it again only after BOOT or the Volume+Tuning knobs are held (the recovery
    // gesture): someone nearby can't knock it off the network and point it at theirs.
    bool mayOpen = !netcfg::hasWifi() || recoveryHeld;
    if (!netcfg::inSetupPortal() && mayOpen && now - offlineSince > limit) netcfg::startSetupPortal();
  }
  netcfg::loopSetupPortal();
  bool netOk = up && net::lastStatus().valid;
  if (netOk != state.netOk) {
    state.netOk = netOk;
    touchState(false);
  }

  InputEvents ev;
  inputs::poll(now, ev);
  outage::loop(now);  // the mains sense was just read with the keys
  if (selftest::active()) {  // bench test: report, don't act
    selftest::loop(now, ev);
    ir::poll(now, false);
  } else if (!fwupdate::installing()) {
    panel::handle(ev);
    ir::poll(now);
  }

  if (state.pairing && now - state.pairingSince > PAIRING_TIMEOUT_MS) cmd::cancelPairing();
  if (state.sleepAt && (int32_t)(now - state.sleepAt) >= 0) {
    announce::Quiet q;  // whoever set it may be asleep
    cmd::setPower(false);
  }

  radio::update(now);
  sked::loop(now);
  local::loop(now);
  weather::loop(now);
  wxalerts::loop(now);
  streams::loop(now);
  fwupdate::loop(now);
  storage::loop(now);  // notices the SD card being taken out
  rollback::loop(now, up);
  recoveryButton(now);
  ha::loop(now);
  cloud::loop(now);
  library::loop();
  wake::loop(now);
  announce::loop();
  fx::loop(now);
  knobs::loop(now);
  followAmp();
  power::update(now);
  lights::render(now);
  web::loop(now);
  stateSaveIfDue(now);

  delay(2);  // ~500 Hz loop; the dial motor runs in its own task
}
