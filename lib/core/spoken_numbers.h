#pragma once
// Reading a frequency out the way a broadcaster says it, from short recorded pieces (units) the
// radio joins into one announcement: FM 98.7 is "ninety-eight point seven F.M.", FM 101.1 "one oh
// one point one F.M.", AM 1440 "fourteen forty A.M.", AM 700 "seven hundred A.M.", SW 9585 kHz
// "nine point five eight five megahertz".
//
// Units are cut out of whole readings like these (tools/gen_elevenlabs.py, the numbers set), never
// recorded on their own, so each keeps the inflection of where it was said. A word can sit in three
// places, each its own unit: first (first-98), in the middle (mid-point) and last, just before the
// tag (last-7); the tag ends the reading (tag-fm). The units are 16-bit mono WAV, so the radio can
// join them sample for sample (MP3 would put a gap at every join). Host-tested.
#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

#include "bands.h"

namespace shantyman {

// The units for a frequency, in order: "<place>-<word>" with place first, mid or last and word 1..99
// ("98" is "ninety-eight"), oh (zero read as a digit), point, hundred or thousand; then tag-am,
// tag-fm or tag-mhz. A one-word number is "last" ("ninety F.M." is last-90 tag-fm).
std::vector<std::string> spokenFrequency(Band band, uint32_t khz);

// Every unit spokenFrequency gives anywhere on the radio's bands: what a voice needs, sorted.
std::vector<std::string> frequencyUnits();

// What can stand in for a unit a voice doesn't have, best first: the same word from another place,
// then a two-digit word as its tens and its digit ("first-98" as first-90 mid-8).
std::vector<std::vector<std::string>> unitStandIns(const std::string& unit);

// The announcement id for a frequency ("f-fm-98700"), and back: false if it isn't one, or is off
// the band.
std::string frequencyClipId(Band band, uint32_t khz);
bool parseFrequencyClipId(const char* id, Band& band, uint32_t& khz);

// WAV: where a file's samples are (the "data" chunk) and their format; false if it isn't a PCM WAV.
// And the 44-byte header for 16-bit mono samples.
struct WavFormat {
  uint32_t rate = 0;
  uint16_t channels = 0, bits = 0;
};
bool wavSamples(const uint8_t* p, size_t n, size_t& start, size_t& len, WavFormat& f);
void wavHeader(uint8_t out[44], uint32_t rate, uint32_t dataBytes);

}  // namespace shantyman
