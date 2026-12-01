#pragma once
// Stage 2, real radio: an Si4732 receiver on the I2C bus (reset on PIN_SI4732_RESET), its audio
// into the WiiM's line input through a relay (PIN_INPUT_RELAY: on = the receiver, off = the
// turntable). Found at start-up; without it everything plays as streams, as before.
#include <Arduino.h>

#include "bands.h"

namespace tuner {

bool begin();      // false if no receiver answers (the relay is set to the turntable either way)
bool fitted();
void tune(shantyman::Band b, uint32_t khz);  // switches band first if needed
void mute(bool on);
void route(bool receiver);  // the input relay: the receiver or the turntable to the WiiM's line in

struct Signal {
  uint8_t rssi = 0, snr = 0;  // dBµV, dB
  bool stereo = false;
};
void poll(uint32_t now);    // signal and RDS, about 4 times a second while playing
Signal signal();
String rdsName();           // an FM station's own name, "" until it comes through

}  // namespace tuner
