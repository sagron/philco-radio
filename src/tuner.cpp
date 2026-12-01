#include "tuner.h"

#include <SI4735.h>

#include "config.h"
#include "tuner_logic.h"

using shantyman::Band;

namespace tuner {

static SI4735 rx;
static bool ok = false, muted = true, bandSet = false;
static Band band = Band::FM;
static uint16_t units = 0;
static Signal sig;
static String rds;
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

bool begin() {
  if (PIN_INPUT_RELAY >= 0) {
    pinMode(PIN_INPUT_RELAY, OUTPUT);
    digitalWrite(PIN_INPUT_RELAY, LOW);  // the turntable until the receiver plays
  }
  if (PIN_SI4732_RESET < 0) return false;
  int16_t addr = rx.getDeviceI2CAddress(PIN_SI4732_RESET);  // resets it and looks at both addresses
  if (!addr) {
    log_i("No Si4732 receiver: radio bands play as streams");
    return false;
  }
  rx.setup(PIN_SI4732_RESET, POWER_UP_FM);
  ok = true;
  setBand(Band::FM, shantyman::tunerUnits(Band::FM, 97300));
  log_i("Si4732 receiver at 0x%02X", addr);
  return true;
}

bool fitted() { return ok; }

void tune(Band b, uint32_t khz) {
  if (!ok) return;
  uint16_t u = shantyman::tunerUnits(b, khz);
  if (!bandSet || b != band) setBand(b, u);
  else if (u != units) rx.setFrequency(u);
  if (u != units || b != band) { rds = ""; sig = Signal(); }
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
    }
  }
}

Signal signal() { return sig; }
String rdsName() { return rds; }

}  // namespace tuner
