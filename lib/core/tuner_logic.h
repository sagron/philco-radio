#pragma once
// Stage 2, real radio: the Si4732 receiver's numbers and the choices around it. Pure C++, tested on
// a PC; src/tuner.cpp drives the chip.
#include <stddef.h>
#include <stdint.h>

#include <string>

#include "bands.h"

namespace shantyman {

// The receiver's range for a band, in the chip's units: kHz on AM and shortwave, 10 kHz on FM.
struct TunerRange {
  uint16_t from, to, step;
  bool fm;
};
TunerRange tunerRange(Band b);
uint16_t tunerUnits(Band b, uint32_t khz);  // a dial frequency → the chip's units (clamped to the band)
uint32_t tunerKhz(Band b, uint16_t units);

// How a band plays: over the air (the receiver) or as internet streams. Each band has its own
// setting; a band set to streams plays over the air while the internet is down, if it can.
enum class RadioPath : uint8_t { Stream, Receiver };
RadioPath radioPath(bool receiverFitted, bool bandUsesReceiver, bool internetUp);

// A station worth stopping on rather than noise, from the receiver's signal strength (dBµV) and
// signal-to-noise ratio (dB). FM needs more than AM; shortwave stations are often weak.
bool tunerOnStation(Band b, uint8_t rssi, uint8_t snr);
// Signal bars 0..4 for the app.
int tunerBars(Band b, uint8_t rssi, uint8_t snr);

// RDS text (an FM station's name or its scrolling text): printable characters only, spaces
// trimmed and squeezed, at most `max` characters. Empty when nothing useful came through.
std::string cleanRds(const char* s, size_t max);

}  // namespace shantyman
