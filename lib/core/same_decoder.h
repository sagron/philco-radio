#pragma once
// SAME (Specific Area Message Encoding): the data bursts NOAA Weather Radio (and the Emergency
// Alert System) send before an alert. A second weather-band receiver's audio is sampled by the
// controller and decoded here, so the radio knows which alert it is and which counties it covers
// without the obsolete Si4707.
//
// On air: AFSK at 520.83 baud, mark (1) 2083.3 Hz, space (0) 1562.5 Hz, bytes sent LSB first with
// no start or stop bits. Each burst: 16 preamble bytes (0xAB), then the header
// "ZCZC-ORG-EEE-PSSCCC-PSSCCC+TTTT-JJJHHMM-LLLLLLLL-" (or "NNNN" for end of message), sent three
// times about a second apart. Pure C++, tested on a PC.
#include <stdint.h>

#include <string>
#include <vector>

namespace shantyman {

struct SameMessage {
  bool eom = false;                    // "NNNN": the end of the message
  std::string org;                     // WXR (NWS), EAS, CIV, PEP
  std::string event;                   // TOR, SVR, FFW… (sameEvent() names it)
  std::vector<std::string> locations;  // PSSCCC: part of county (0 = all), state FIPS, county FIPS (000 = whole state)
  int purgeMinutes = 0;                // valid for this long from issue
  int issueDay = 0, issueHour = 0, issueMinute = 0;  // Julian day and UTC time
  std::string sender;                  // the station or office, e.g. "KOUN/NWS"
};

// "ZCZC-WXR-TOR-040109+0030-3401234-KOUN/NWS-" or "NNNN". False if it isn't a valid header.
bool parseSame(const std::string& s, SameMessage& out);
// Does the alert cover one of these counties ("040109", or "40109" without the part digit)? A
// location with part 0 covers the whole county, county 000 the whole state. Empty `mine`: yes.
bool sameCovers(const std::vector<std::string>& locations, const std::vector<std::string>& mine);
// When it was issued, as Unix seconds (the header has the day of the year and UTC time, not the
// year: the year is the one that puts it closest to `nowUnix`). 0 if `nowUnix` isn't a real time.
int64_t sameIssued(const SameMessage& m, int64_t nowUnix);
// A county's SAME code from its NWS county zone ("OKC109" → "040109"); "" if unknown.
std::string sameFromNwsZone(const std::string& zone);

// Demodulator: feed audio samples (any rate from 8 kHz up, 16-bit), read finished bursts.
class SameDemod {
 public:
  explicit SameDemod(float sampleRate);
  void push(const int16_t* samples, size_t n);
  bool pop(std::string& burst);  // a burst's text ("ZCZC-…" or "NNNN"), oldest first

 private:
  void sample(float x);
  void takeBit(int b);
  void hunt();
  float fs_, spb_;                  // samples per bit
  size_t n_;                        // the correlation window: one bit
  size_t pos_ = 0, filled_ = 0, sinceExact_ = 0;
  float mi_ = 0, mq_ = 0, si_ = 0, sq_ = 0;  // sliding correlators for mark and space
  float mPhase_ = 0, sPhase_ = 0, mStep_, sStep_;
  std::vector<float> mc_, ms_, sc_, ss_;     // the products in the window, to slide them out
  float dc_ = 0;
  float last_ = 0, clock_ = 0;      // bit clock: samples since the last bit was taken
  uint8_t shift_ = 0;
  int bitsInByte_ = -1;             // -1: hunting for the preamble
  int preambleSeen_ = 0;
  std::string text_;
  int dashesAfterPlus_ = -1;
  std::vector<std::string> out_;
};

// Bursts come three times: a message counts once two copies agree (or the first copy, if it
// parsed, when no second one arrives within `waitMs`).
class SameVoter {
 public:
  void burst(const std::string& text, uint32_t nowMs);
  bool take(SameMessage& msg, uint32_t nowMs, uint32_t waitMs = 4000);

 private:
  std::vector<std::string> copies_;
  uint32_t at_ = 0;
  bool ready_ = false;
  std::string chosen_;
  bool doneEom_ = false;
  uint32_t doneAt_ = 0;
  bool anyDone_ = false;
};

}  // namespace shantyman
