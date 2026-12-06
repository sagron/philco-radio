#include "nbfm.h"

#include <math.h>

namespace shantyman {

static const float PI_F = 3.14159265f;

// A windowed-sinc low-pass (Blackman), unity gain at DC.
static std::vector<float> lowpass(size_t taps, float cutoff, float rate) {
  std::vector<float> h(taps);
  float fc = cutoff / rate, sum = 0;
  int m = (int)taps - 1;
  for (int i = 0; i <= m; i++) {
    float x = i - m / 2.0f;
    float s = x == 0 ? 2 * fc : sinf(2 * PI_F * fc * x) / (PI_F * x);
    float w = 0.42f - 0.5f * cosf(2 * PI_F * i / m) + 0.08f * cosf(4 * PI_F * i / m);
    h[i] = s * w;
    sum += h[i];
  }
  for (float& v : h) v /= sum;
  return h;
}

NbfmDemod::NbfmDemod(uint32_t iqRate, int32_t offsetHz) : rate_(iqRate) {
  if (iqRate < 64000 || iqRate % 32000) return;
  dec1_ = (int)(iqRate / 32000);
  // The channel: ±7.5 kHz passes (5 kHz deviation, 3 kHz audio), gone by 16 kHz (the alias edge
  // at 32 kHz). About 12 taps per output sample.
  h1_ = lowpass((size_t)(12 * dec1_) | 1, 8000, (float)iqRate);
  h2_ = lowpass(31, 4000, 32000);  // audio: up to 4 kHz (the SAME tones are 1.6–2.1 kHz)
  bi_.assign(h1_.size() * 2, 0);
  bq_.assign(h1_.size() * 2, 0);
  ba_.assign(h2_.size() * 2, 0);
  float w = -2 * PI_F * (float)offsetHz / (float)iqRate;  // shift the channel down to 0 Hz
  stepRe_ = cosf(w);
  stepIm_ = sinf(w);
  ok_ = true;
}

void NbfmDemod::push(const uint8_t* iq, size_t bytes, std::vector<int16_t>& audio) {
  if (!ok_) return;
  const size_t n1 = h1_.size(), n2 = h2_.size();
  // ±5 kHz deviation at 32 kHz is ±0.98 rad a sample: that to about 70 % of full scale.
  const float gain = 0.7f * 32767.0f / (2 * PI_F * 5000.0f / 32000.0f);
  for (size_t k = 0; k + 1 < bytes; k += 2) {
    float i = (iq[k] - 127.5f) * (1 / 128.0f), q = (iq[k + 1] - 127.5f) * (1 / 128.0f);
    inPow_ += i * i + q * q;
    // shift: (i + jq)(cos + j sin)
    float si = i * ncoRe_ - q * ncoIm_, sq = i * ncoIm_ + q * ncoRe_;
    float nr = ncoRe_ * stepRe_ - ncoIm_ * stepIm_;
    ncoIm_ = ncoRe_ * stepIm_ + ncoIm_ * stepRe_;
    ncoRe_ = nr;
    if (++renorm_ == 1024) {  // keep the oscillator on the unit circle
      renorm_ = 0;
      float m = 1.0f / sqrtf(ncoRe_ * ncoRe_ + ncoIm_ * ncoIm_);
      ncoRe_ *= m, ncoIm_ *= m;
    }
    bi_[pos1_] = bi_[pos1_ + n1] = si;
    bq_[pos1_] = bq_[pos1_ + n1] = sq;
    if (++pos1_ == n1) pos1_ = 0;
    if (++phase1_ < dec1_) continue;
    phase1_ = 0;
    // One 32 kHz sample: the filter over the last n1 inputs (oldest first from pos1_).
    float ci = 0, cq = 0;
    const float* xi = &bi_[pos1_];
    const float* xq = &bq_[pos1_];
    for (size_t t = 0; t < n1; t++) ci += h1_[t] * xi[t], cq += h1_[t] * xq[t];
    chPow_ += ci * ci + cq * cq;
    if (++chN_ >= 16000) {
      chDb_ = 10 * log10f((float)(chPow_ / chN_) + 1e-12f);
      inDb_ = 10 * log10f((float)(inPow_ / (chN_ * (double)dec1_)) + 1e-12f);
      chPow_ = inPow_ = 0;
      chN_ = 0;
    }
    // FM: the phase step between samples.
    float dr = ci * lastI_ + cq * lastQ_, di = cq * lastI_ - ci * lastQ_;
    lastI_ = ci, lastQ_ = cq;
    float a = atan2f(di, dr) * gain;
    ba_[pos2_] = ba_[pos2_ + n2] = a;
    if (++pos2_ == n2) pos2_ = 0;
    if (++phase2_ < 2) continue;
    phase2_ = 0;
    float o = 0;
    const float* xa = &ba_[pos2_];
    for (size_t t = 0; t < n2; t++) o += h2_[t] * xa[t];
    if (o > 32767) o = 32767;
    if (o < -32768) o = -32768;
    audio.push_back((int16_t)o);
  }
}

float NbfmDemod::inputDb() const { return inDb_; }
float NbfmDemod::channelDb() const { return chDb_; }

// ---------- the tone
ToneDetector::ToneDetector(float rate, float hz) : n_((int)(rate * 0.1f)) {
  coeff_ = 2 * cosf(2 * PI_F * hz / rate);
}

void ToneDetector::push(const int16_t* s, size_t n) {
  for (size_t k = 0; k < n; k++) {
    float x = s[k] * (1 / 32768.0f);
    float s0 = x + coeff_ * s1_ - s2_;
    s2_ = s1_;
    s1_ = s0;
    energy_ += x * x;
    if (++i_ < n_) continue;
    // Goertzel: the tone's share of the block's energy (1 for a pure tone).
    float p = s1_ * s1_ + s2_ * s2_ - coeff_ * s1_ * s2_;
    float share = energy_ > 1e-9 ? (float)(2 * p / (n_ * energy_)) : 0;
    bool hit = share > 0.5f && energy_ / n_ > 1e-5;
    if (hit) {
      hits_++;
      misses_ = 0;
    } else {
      misses_++;
      if (!on_) hits_ = 0;
    }
    if (!on_ && hits_ >= 8) on_ = true;
    if (on_ && misses_ >= 3) on_ = false, hits_ = 0;
    i_ = 0;
    s1_ = s2_ = 0;
    energy_ = 0;
  }
}

}  // namespace shantyman
