#pragma once
// Stage 2, real radio: an Si4732 receiver on the I2C bus (reset on PIN_SI4732_RESET), its audio
// into the WiiM's line input through a relay (PIN_INPUT_RELAY: on = the receiver, off = the
// turntable). Found at start-up; without it everything plays as streams, as before.
#include <Arduino.h>

#include "bands.h"
#include "tuner_logic.h"

#include <vector>

namespace tuner {

bool begin();      // false if no receiver answers (the relay is set to the turntable either way)
bool fitted();
void tune(shantyman::Band b, uint32_t khz);  // switches band first if needed
void mute(bool on);
void route(bool receiver);  // the input relay: the receiver or the turntable to the WiiM's line in
void applyRoute();          // set the relay again (held low in a power cut: its coil supply is dark)

struct Signal {
  uint8_t rssi = 0, snr = 0;  // dBµV, dB
  bool stereo = false;
};
void poll(uint32_t now);    // signal and RDS, about 4 times a second while playing
Signal signal();
String rdsName();           // an FM station's own name, "" until it comes through
String rdsText();           // its RadioText (often "Artist - Title"), "" until it comes through
int rdsPty();               // its programme type (0 = none; shantyman::rdsPtyName)

// The NOAA weather band (162.400–162.550 MHz), on receivers that have it (Si4742/43; the Si4732
// doesn't). Tuning any other band afterwards leaves it.
bool hasWeatherBand();
uint8_t partNumber();       // 32 for an Si4732, 43 for an Si4743…
uint8_t address();          // its I2C address (0x11 or 0x63)
bool wbTune(uint32_t khz);  // the receiver on a weather channel (stays muted until mute(false))
bool wbActive();
uint32_t wbKhz();
bool wbTone();              // the station's 1050 Hz alert tone is on now (read by poll)
uint32_t wbStrongest();     // the clearest of the seven channels here (tunes each; a second or two)

// Scanning a band for stations (in the background, from poll): the audio is muted meanwhile, and
// afterwards the receiver goes back to `backBand`/`backKhz`.
bool startScan(shantyman::Band b, shantyman::Band backBand, uint32_t backKhz);
void stopScan();
bool scanning();
int scanPercent();
shantyman::Band scanBand();                        // the band of the scan running or last finished
const std::vector<shantyman::ScanHit>& scanFound();  // the last finished scan's stations
bool scanDone();                                   // a scan has finished since start-up

}  // namespace tuner
