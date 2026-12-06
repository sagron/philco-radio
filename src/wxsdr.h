#pragma once
// The weather receiver as a USB software-defined radio: an RTL-SDR dongle (the RTL-SDR Blog V4
// first; V3, V4L and Nooelec SMArt v5 profiles exist) on the ESP32-P4's high-speed USB host,
// through the esp-rtl-sdr driver. Its raw samples become 16 kHz audio here (lib/core/nbfm), fed
// to the SAME decoder and the 1050 Hz tone detector; for the live broadcast the audio goes out of
// a small I2S DAC (PCM5102A) into the audio switch, where the Si4743's audio would go.
//
// Built only in the shantyman-sdr environment (SHANTYMAN_SDR=1): the driver is AGPL-3.0, so the
// standard firmware doesn't include it. Without it every call here is a harmless no-op.
#include <stdint.h>

namespace wxsdr {

bool built();
bool begin();                // start the USB host client; the dongle may come later
bool streaming();            // a dongle is attached and sending samples
const char* status();        // for Setup: "not in this firmware", "waiting for the dongle", "RTL-SDR Blog V4"…
void tune(uint32_t khz);     // the weather channel (applied by its task)
uint32_t khz();
uint32_t strongest();        // the clearest of the seven channels (blocks a few seconds)
bool tone();                 // the 1050 Hz alert tone, now
float channelDb();           // the channel's level, dB below full scale (-100 until known)
void route(bool on);         // play its audio out of the DAC (the live broadcast)

}  // namespace wxsdr
