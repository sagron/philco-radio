#pragma once
// The weather receiver, parked on the NOAA weather band all the time, so on-air alerts are heard
// whatever the main receiver is doing. Two kinds, picked by a setting (automatic: the SDR when it's
// streaming, else the chip); the SDR build has no pin for the chip's clock, so in practice one:
// - a USB software-defined radio (src/wxsdr: an RTL-SDR dongle on the P4's USB host), its audio
//   made here from raw samples and played out of a small DAC;
// - an Si4743 chip, as below, clocked by the P4 (config.h, PIN_WX_CLOCK).
// Whichever is in use, its audio goes through the SAME decoder.
//
// The Si4743: Its audio is sampled (an ADC pin, 16 kHz) and the
// station's SAME data decoded in a task of its own (lib/core/same_decoder): which alert, which
// counties, and the end of the message. The 1050 Hz tone comes from the chip itself. To play the
// broadcast, an audio switch (PIN_WX_ROUTE) puts its audio on the WiiM's line input in place of
// the main receiver (an Si4732, which has no weather band), so the main one stays on its station.
#include <stdint.h>

#include "same_decoder.h"

namespace wxwatch {

enum class Source : uint8_t { None = 0, Chip, Sdr };
enum class Pref : uint8_t { Auto = 0, Chip, Sdr };

bool begin();     // after tuner::begin(): false if neither kind can be there
bool fitted();    // a weather receiver is working now
void setPref(Pref p);
Source active();
const char* name(Source s);   // "Si4743", "USB SDR"
bool chipFitted();
const char* sdrStatus();      // wxsdr::status()
// Audio from a receiver (its own task): decoded if it's the one in use.
void feedAudio(Source from, const int16_t* pcm, size_t n);
void loop(uint32_t now);      // signal and tone over I2C (the main task: it shares the bus)
bool tune(uint32_t khz);
void route(bool on);          // its audio to the line input (true) or the main receiver's (false)
bool canPlay();               // its audio can reach the line input (the SDR needs its DAC)
uint32_t khz();
uint32_t strongest();         // the clearest of the seven channels here (a second or two)
bool tone();                  // the station's 1050 Hz alert tone, now
int signalDb();               // the channel's level (chip: RSSI in dBµV; SDR: dB below full scale)
bool take(shantyman::SameMessage& m, uint32_t now);  // a decoded message (oldest first)
uint32_t burstsHeard();       // SAME bursts decoded since start-up (for the bench check)

}  // namespace wxwatch
