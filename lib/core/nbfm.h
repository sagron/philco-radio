#pragma once
// Narrowband FM for the weather band from a software-defined radio: raw IQ samples in (unsigned
// 8-bit, interleaved, as an RTL-SDR sends them), 16 kHz audio out, for the SAME decoder, the
// alert tone and the live broadcast. NOAA Weather Radio is FM with ±5 kHz deviation on 25 kHz
// channels.
//
// The SDR is tuned beside the channel (`offsetHz` away, a quarter of the sample rate works well),
// so its DC spike and the noise around it stay out of the channel. Then: shift the channel to 0 Hz,
// low-pass and decimate to 32 kHz, FM discriminator, low-pass and decimate to 16 kHz.
// Pure C++, tested on a PC.
#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace shantyman {

class NbfmDemod {
 public:
  // iqRate: a multiple of 32 kHz (256000 for an RTL-SDR's low band, 960000…).
  NbfmDemod(uint32_t iqRate, int32_t offsetHz);
  bool ok() const { return ok_; }
  void push(const uint8_t* iq, size_t bytes, std::vector<int16_t>& audio);  // appends audio
  float inputDb() const;    // everything the SDR hears, dB below full scale
  float channelDb() const;  // just the channel
  static const uint32_t AUDIO_RATE = 16000;

 private:
  bool ok_ = false;
  uint32_t rate_;
  int dec1_;                         // iqRate / 32000
  std::vector<float> h1_, h2_;       // channel filter (at iqRate), audio filter (at 32 kHz)
  std::vector<float> bi_, bq_;       // channel filter history, twice over (no wrap in the dot product)
  size_t pos1_ = 0;
  int phase1_ = 0;
  std::vector<float> ba_;            // audio filter history
  size_t pos2_ = 0;
  int phase2_ = 0;
  float ncoRe_ = 1, ncoIm_ = 0, stepRe_, stepIm_;
  int renorm_ = 0;
  float lastI_ = 1, lastQ_ = 0;
  double inPow_ = 0, chPow_ = 0;
  float inDb_ = -100, chDb_ = -100;
  uint32_t inN_ = 0, chN_ = 0;
};

// A steady tone (the weather radio's 1050 Hz alert tone) in audio: on once most of the energy has
// been at that frequency for about 0.8 s, off again after 0.3 s without it.
class ToneDetector {
 public:
  ToneDetector(float rate, float hz);
  void push(const int16_t* s, size_t n);
  bool on() const { return on_; }

 private:
  float coeff_;
  int n_, i_ = 0;
  float s1_ = 0, s2_ = 0;
  double energy_ = 0;
  int hits_ = 0, misses_ = 0;
  bool on_ = false;
};

}  // namespace shantyman
