#pragma once
// Turns raw audio from the PCM1808 line-in ADC into a few numbers the lights can use.
// Left channel: the WiiM's sub out (split off the feed to the Fosi), so it carries the bass.
// Right channel (optional): full range, e.g. from a speaker-level to line-level converter.
// With nothing on the right, the bass channel stands in for everything.
#include <cstddef>
#include <cstdint>

namespace shantyman {

constexpr int MUSIC_BANDS = 8;  // ~50 Hz .. 6 kHz, one octave apart

struct MusicFeatures {
  bool present = false;   // the ADC is fitted (samples vary)
  bool active = false;    // there is sound right now (above the noise gate)
  float level = 0;        // overall loudness, 0..1 after automatic gain
  float bass = 0;         // bass energy, 0..1 after automatic gain
  uint32_t beats = 0;     // counts up on each detected beat
  float bands[MUSIC_BANDS] = {};  // 0..1 per band, low to high
};

class MusicAnalyzer {
 public:
  explicit MusicAnalyzer(float sampleRate);
  // Interleaved stereo frames, 32-bit left-justified (24-bit ADC data in the top bits).
  void process(const int32_t* frames, size_t nFrames);
  const MusicFeatures& features() const { return out_; }

 private:
  struct Biquad {
    float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float run(float x) {
      float y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2;
      z2 = b2 * x - a2 * y;
      return y;
    }
  };
  struct Agc {  // follows the recent peak so effects work at any volume
    float peak = 0;
    float norm(float v, float dt, float floor);
  };
  float fs_;
  Biquad band_[MUSIC_BANDS];
  Agc agcLevel_, agcBass_, agcBand_[MUSIC_BANDS];
  float rightRms_ = 0;        // slow average: is anything on the right channel?
  float bassAvg_ = 0;         // ~1 s average for beat detection
  float sinceBeat_ = 1, sinceVaried_ = 99;
  int32_t lastSample_ = 0;
  MusicFeatures out_;
};

}  // namespace shantyman
