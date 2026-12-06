#include "tuner.h"

#include <SI4735.h>
#include <Wire.h>

#include "config.h"
#include "tuner_logic.h"

using shantyman::Band;

namespace tuner {

static SI4735 rx;
static bool ok = false, muted = true, bandSet = false;
static Band band = Band::FM;
static uint16_t units = 0;
static Signal sig;
static String rds, rdsRt, rdsRtLast;
static int pty = 0;
static int16_t addr = 0;
static uint8_t pn = 0;              // the part number from GET_REV (32, 35, 43…)
static bool wb = false, wbToneOn = false;
static uint32_t wbAt = 0;
static uint32_t lastPoll = 0;

// The scan: one frequency at a time, reading the signal once it settles.
static struct {
  bool running = false, done = false, wasMuted = true;
  Band band = Band::FM, backBand = Band::FM;
  uint32_t backKhz = 0, at = 0;
  size_t i = 0;
  std::vector<uint32_t> plan;
  std::vector<shantyman::ScanHit> readings, found;
} sc;

// The band's own settings on the chip: FM with RDS and the region's de-emphasis; AM with a 6 kHz
// filter for broadcast stations, 4 kHz on shortwave (less splatter from neighbours). Soft mute is
// kept light so the noise between stations is heard, as on the original set.
static void setBand(Band b, uint16_t u) {
  shantyman::TunerRange r = shantyman::tunerRange(b);
  if (r.fm) {
    rx.setFM(r.from, r.to, u, r.step);
    rx.setFMDeEmphasis(TUNER_FM_DEEMPHASIS_US == 50 ? 1 : 2);
    rx.setRdsConfig(1, 2, 2, 2, 2);
    rx.setFmSoftMuteMaxAttenuation(4);
  } else {
    rx.setAM(r.from, r.to, u, r.step);
    rx.setBandwidth(b == Band::SW ? 1 : 0, 1);
    rx.setAmSoftMuteMaxAttenuation(4);
  }
  rx.setVolume(TUNER_VOLUME);  // a change of mode powers the chip down and up: set again
  rx.setAudioMute(muted);
  band = b;
  bandSet = true;
}

// A command the library doesn't have (the weather band): send it, wait for clear-to-send, read the
// response (AN332). VERIFY on the bench with an Si4743.
static bool command(const uint8_t* c, size_t n, uint8_t* resp = nullptr, size_t rn = 0) {
  Wire.beginTransmission((uint8_t)addr);
  Wire.write(c, n);
  if (Wire.endTransmission() != 0) return false;
  uint32_t t0 = millis();
  do {
    delay(2);
    size_t want = rn ? rn : 1;
    if (Wire.requestFrom((uint8_t)addr, (uint8_t)want) != want) continue;
    uint8_t st = Wire.read();
    if (st & 0x80) {  // CTS
      if (resp) {
        resp[0] = st;
        for (size_t i = 1; i < rn; i++) resp[i] = Wire.read();
      }
      while (Wire.available()) Wire.read();
      return true;
    }
    while (Wire.available()) Wire.read();
  } while (millis() - t0 < 600);
  return false;
}

bool begin() {
  if (PIN_INPUT_RELAY >= 0) {
    pinMode(PIN_INPUT_RELAY, OUTPUT);
    digitalWrite(PIN_INPUT_RELAY, LOW);  // the turntable until the receiver plays
  }
  if (PIN_SI4732_RESET < 0) return false;
  addr = rx.getDeviceI2CAddress(PIN_SI4732_RESET);  // resets it and looks at both addresses
  if (!addr) {
    log_i("No Si4732 receiver: radio bands play as streams");
    return false;
  }
  rx.setup(PIN_SI4732_RESET, POWER_UP_FM);
  ok = true;
  {
    uint8_t c[] = {0x10}, r[9] = {0};  // GET_REV: which part this is
    if (command(c, sizeof c, r, sizeof r)) pn = r[1];
  }
  setBand(Band::FM, shantyman::tunerUnits(Band::FM, 97300));
  log_i("Si47%02u receiver at 0x%02X%s", pn, addr, hasWeatherBand() ? " (weather band)" : "");
  return true;
}

bool fitted() { return ok; }

void tune(Band b, uint32_t khz) {
  if (!ok) return;
  if (wb) {  // leaving the weather band: the band's own setup again
    wb = false;
    bandSet = false;
    wbToneOn = false;
  }
  uint16_t u = shantyman::tunerUnits(b, khz);
  if (!bandSet || b != band) setBand(b, u);
  else if (u != units) rx.setFrequency(u);
  if (u != units || b != band) { rds = rdsRt = rdsRtLast = ""; pty = 0; sig = Signal(); }
  units = u;
}

void mute(bool on) {
  muted = on;
  if (ok) rx.setAudioMute(on);
}

void route(bool receiver) {
  if (PIN_INPUT_RELAY >= 0) digitalWrite(PIN_INPUT_RELAY, receiver ? HIGH : LOW);
}

static void scanStep(uint32_t now) {
  if (now - sc.at < shantyman::scanSettleMs(sc.band)) return;
  rx.getCurrentReceivedSignalQuality();
  sc.readings.push_back({sc.plan[sc.i], rx.getCurrentRSSI(), rx.getCurrentSNR()});
  if (++sc.i < sc.plan.size()) {
    tune(sc.band, sc.plan[sc.i]);
    sc.at = now;
    return;
  }
  sc.found = shantyman::scanPeaks(sc.band, sc.readings);
  sc.readings.clear();
  sc.running = false;
  sc.done = true;
  tune(sc.backBand, sc.backKhz);
  mute(sc.wasMuted);
  log_i("Scan found %u stations", (unsigned)sc.found.size());
}

bool startScan(Band b, Band backBand, uint32_t backKhz) {
  if (!ok) return false;
  if (!sc.running) sc.wasMuted = muted;
  sc.running = true;
  sc.band = b;
  sc.backBand = backBand;
  sc.backKhz = backKhz;
  sc.plan = shantyman::scanPlan(b);
  sc.readings.clear();
  sc.readings.reserve(sc.plan.size());
  sc.i = 0;
  mute(true);  // signal readings work with the audio muted
  tune(b, sc.plan[0]);
  sc.at = millis();
  return true;
}

void stopScan() {
  if (!sc.running) return;
  sc.running = false;
  sc.readings.clear();
  tune(sc.backBand, sc.backKhz);
  mute(sc.wasMuted);
}

bool scanning() { return sc.running; }
int scanPercent() { return sc.plan.empty() ? 0 : (int)(sc.i * 100 / sc.plan.size()); }
Band scanBand() { return sc.band; }
const std::vector<shantyman::ScanHit>& scanFound() { return sc.found; }
bool scanDone() { return sc.done; }

void poll(uint32_t now) {
  if (ok && sc.running) return scanStep(now);
  if (ok && wb) {  // the weather band: signal and the alert tone, muted or not
    if (now - lastPoll < 500) return;
    lastPoll = now;
    uint8_t q[] = {0x53, 0x01}, rq[6] = {0};  // WB_RSQ_STATUS
    if (command(q, sizeof q, rq, sizeof rq)) sig.rssi = rq[4], sig.snr = rq[5];
    uint8_t a[] = {0x55, 0x01}, ra[3] = {0};  // WB_ASQ_STATUS: bit 0 of the third byte = 1050 Hz tone present
    if (command(a, sizeof a, ra, sizeof ra)) wbToneOn = ra[2] & 1;
    return;
  }
  if (!ok || muted || now - lastPoll < 250) return;
  lastPoll = now;
  rx.getCurrentReceivedSignalQuality();
  sig.rssi = rx.getCurrentRSSI();
  sig.snr = rx.getCurrentSNR();
  sig.stereo = band == Band::FM && rx.getCurrentPilot();
  if (band == Band::FM) {
    rx.getRdsStatus();
    if (rx.getRdsReceived() && rx.getRdsSync() && rx.getRdsSyncFound()) {
      std::string n = shantyman::cleanRds(rx.getRdsText0A(), 8);
      if (n.size() >= 2) rds = n.c_str();
      // RadioText arrives in pieces: kept once the same text comes twice in a row.
      std::string t = shantyman::cleanRds(rx.getRdsText2A(), 64);
      if (t.size() >= 3) {
        if (rdsRtLast == t.c_str()) rdsRt = rdsRtLast;
        rdsRtLast = t.c_str();
      }
      pty = rx.getRdsProgramType();
    }
  }
}

Signal signal() { return sig; }
String rdsName() { return rds; }
String rdsText() { return rdsRt; }
int rdsPty() { return pty; }

uint8_t partNumber() { return pn; }
bool hasWeatherBand() { return ok && (pn == 42 || pn == 43 || pn == 36 || pn == 37 || pn == 38 || pn == 39); }
bool wbActive() { return wb; }
uint32_t wbKhz() { return wb ? wbAt : 0; }
bool wbTone() { return wb && wbToneOn; }

bool wbTune(uint32_t khz) {
  if (!hasWeatherBand() || khz < 162400 || khz > 162550 || sc.running) return false;
  if (!wb) {
    uint8_t down[] = {0x11};
    command(down, sizeof down);
    delay(10);
    uint8_t up[] = {0x01, 0x13, 0x05};  // POWER_UP: crystal, weather band receiver; analog audio out
    if (!command(up, sizeof up)) return false;
    delay(500);  // the crystal settles
    rx.setVolume(TUNER_VOLUME);
    rx.setAudioMute(muted);
    wb = true;
    bandSet = false;  // the next ordinary tune sets its band up again
  }
  uint16_t u = shantyman::wbUnits(khz);
  uint8_t t[] = {0x50, 0x00, (uint8_t)(u >> 8), (uint8_t)(u & 0xFF)};  // WB_TUNE_FREQ
  if (!command(t, sizeof t)) return false;
  for (int i = 0; i < 60; i++) {  // wait for seek/tune complete, then clear it
    uint8_t g[] = {0x14}, r[1] = {0};
    if (command(g, sizeof g, r, 1) && (r[0] & 0x01)) break;
    delay(5);
  }
  uint8_t ts[] = {0x52, 0x01}, tr[6] = {0};  // WB_TUNE_STATUS (clears STC)
  command(ts, sizeof ts, tr, sizeof tr);
  wbAt = khz;
  wbToneOn = false;
  sig = Signal();
  return true;
}

uint32_t wbStrongest() {
  uint32_t best = 0;
  uint8_t bestRssi = 0;
  for (int ch = 1; ch <= 7; ch++) {
    uint32_t k = shantyman::wbChannelKhz(ch);
    if (!wbTune(k)) return 0;
    delay(150);
    uint8_t q[] = {0x53, 0x01}, r[6] = {0};
    if (command(q, sizeof q, r, sizeof r) && r[4] > bestRssi) bestRssi = r[4], best = k;
  }
  if (best) wbTune(best);
  return bestRssi >= 15 ? best : 0;  // nothing usable here: 0
}

}  // namespace tuner
