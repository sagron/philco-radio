#include "music_vis.h"

#include <cmath>

namespace shantyman {

static const float BAND_HZ[MUSIC_BANDS] = {50, 100, 200, 400, 800, 1600, 3200, 6000};
static constexpr float GATE = 3e-4f;  // about -70 dBFS: quieter than this counts as silence

MusicAnalyzer::MusicAnalyzer(float sampleRate) : fs_(sampleRate) {
  for (int b = 0; b < MUSIC_BANDS; b++) {  // RBJ band-pass, constant 0 dB peak gain, Q 1.4
    float f = BAND_HZ[b] < fs_ * 0.45f ? BAND_HZ[b] : fs_ * 0.45f;
    float w = 2 * float(M_PI) * f / fs_, alpha = std::sin(w) / (2 * 1.4f), a0 = 1 + alpha;
    band_[b].b0 = alpha / a0;
    band_[b].b1 = 0;
    band_[b].b2 = -alpha / a0;
    band_[b].a1 = -2 * std::cos(w) / a0;
    band_[b].a2 = (1 - alpha) / a0;
  }
}

float MusicAnalyzer::Agc::norm(float v, float dt, float floor) {
  peak = v > peak ? v : peak * std::exp(-dt / 6.0f);  // forgets a loud passage over ~6 s
  if (peak < floor) peak = floor;
  float r = v / peak;
  return r > 1 ? 1 : r;
}

void MusicAnalyzer::process(const int32_t* frames, size_t n) {
  if (!n) return;
  const float dt = n / fs_;
  double sumL = 0, sumR = 0, sumFull = 0, sumBand[MUSIC_BANDS] = {};
  bool varied = false;
  bool useRight = rightRms_ > GATE;
  for (size_t i = 0; i < n; i++) {
    int32_t l = frames[2 * i], r = frames[2 * i + 1];
    if (l != lastSample_) varied = true;
    lastSample_ = l;
    float xl = l / 2147483648.0f, xr = r / 2147483648.0f;
    float full = useRight ? xr : xl;
    sumL += xl * xl;
    sumR += xr * xr;
    sumFull += full * full;
    for (int b = 0; b < MUSIC_BANDS; b++) {
      float y = band_[b].run(full);
      sumBand[b] += y * y;
    }
  }
  float rmsL = std::sqrt(sumL / n), rmsR = std::sqrt(sumR / n), rmsFull = std::sqrt(sumFull / n);
  rightRms_ += (rmsR - rightRms_) * (dt / 2.0f > 1 ? 1 : dt / 2.0f);

  sinceVaried_ = varied ? 0 : sinceVaried_ + dt;
  out_.present = sinceVaried_ < 2.0f;
  out_.active = out_.present && rmsFull > GATE;

  float release = std::exp(-dt / 0.25f);  // meters fall over ~0.25 s, rise at once
  auto smooth = [&](float& cur, float v) { cur = v > cur ? v : cur * release; };
  float level = out_.active ? agcLevel_.norm(rmsFull, dt, GATE * 4) : 0;
  float bassRaw = rmsL;
  float bass = out_.active ? agcBass_.norm(bassRaw, dt, GATE * 4) : 0;
  smooth(out_.level, level);
  smooth(out_.bass, bass);
  // Each band follows its own peak, but never less than a third of the loudest band's, so a
  // band with almost nothing in it stays dark instead of being turned up to full.
  float loudest = 0;
  for (int b = 0; b < MUSIC_BANDS; b++) loudest = agcBand_[b].peak > loudest ? agcBand_[b].peak : loudest;
  for (int b = 0; b < MUSIC_BANDS; b++) {
    float floor = loudest * 0.33f > GATE ? loudest * 0.33f : GATE;
    float v = out_.active ? agcBand_[b].norm(std::sqrt(sumBand[b] / n), dt, floor) : 0;
    smooth(out_.bands[b], v);
  }

  // Beat: bass jumps well above its recent average, at most ~4 a second.
  sinceBeat_ += dt;
  if (out_.active && bassRaw > bassAvg_ * 1.5f && bassRaw > GATE * 3 && sinceBeat_ > 0.25f) {
    out_.beats++;
    sinceBeat_ = 0;
  }
  float k = dt / 1.0f > 1 ? 1 : dt / 1.0f;
  bassAvg_ += (bassRaw - bassAvg_) * k;
}

}  // namespace shantyman
