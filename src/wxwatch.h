#pragma once
// The second receiver: an Si4743 parked on the NOAA weather band all the time, so on-air alerts
// are heard whatever the main receiver is doing. Its audio is sampled (an ADC pin, 16 kHz) and the
// station's SAME data decoded in a task of its own (lib/core/same_decoder): which alert, which
// counties, and the end of the message. The 1050 Hz tone comes from the chip itself. Its audio
// never reaches the speakers; the main receiver (or the stream) plays the broadcast.
#include <stdint.h>

#include "same_decoder.h"

namespace wxwatch {

bool begin();     // after tuner::begin(): false if it isn't fitted or doesn't answer
bool fitted();
void loop(uint32_t now);      // signal and tone over I2C (the main task: it shares the bus)
bool tune(uint32_t khz);
uint32_t khz();
uint32_t strongest();         // the clearest of the seven channels here (a second or two)
bool tone();                  // the station's 1050 Hz alert tone, now
uint8_t rssi();
uint8_t snr();
bool take(shantyman::SameMessage& m, uint32_t now);  // a decoded message (oldest first)
uint32_t burstsHeard();       // SAME bursts decoded since start-up (for the bench check)

}  // namespace wxwatch
