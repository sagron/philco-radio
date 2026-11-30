#include "haptic.h"

#include <math.h>

namespace shantyman {

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

void Haptic::configure(const HapticConfig& c, float angle) {
  cfg_ = c;
  if (cfg_.width < 0.01f) cfg_.width = 0.01f;
  if (cfg_.maxPos < cfg_.minPos) cfg_.maxPos = cfg_.minPos;
  // Keep the zero (the arrow calibration); find which click the shaft is on now.
  float rel = (angle - zero_) / cfg_.width;
  long p = lroundf(rel) + cfg_.minPos;
  if (cfg_.bounded) p = p < cfg_.minPos ? cfg_.minPos : p > cfg_.maxPos ? cfg_.maxPos : p;
  pos_ = (int16_t)p;
  moving_ = false;
}

void Haptic::setZero(float angle) {
  zero_ = angle;
  pos_ = cfg_.minPos;
  moving_ = false;
}

void Haptic::moveTo(int16_t p) {
  if (cfg_.bounded) p = p < cfg_.minPos ? cfg_.minPos : p > cfg_.maxPos ? cfg_.maxPos : p;
  target_ = p;
  moving_ = p != pos_;
}

float Haptic::update(float angle, float velocity) {
  const float w = cfg_.width;
  // Which click are we nearest? Positions change half way between centres, so a click
  // registers as the knob falls into the next notch.
  float rel = (angle - zero_) / w + cfg_.minPos;
  int16_t nearest = (int16_t)lroundf(rel);

  if (moving_) {
    // Drive toward the target, gently: proportional with a speed limit and damping.
    float err = centre(target_) - angle;
    if (fabsf(err) < w * 0.15f && fabsf(velocity) < 2.0f) {
      moving_ = false;
      pos_ = target_;
    } else {
      // A hand fighting the move (turning hard the other way) cancels it.
      if (velocity * err < 0 && fabsf(velocity) > 8.0f) moving_ = false;
      pos_ = cfg_.bounded ? (int16_t)clampf(nearest, cfg_.minPos, cfg_.maxPos) : nearest;
      return clampf(err * 2.5f - velocity * 0.08f, -0.6f, 0.6f);
    }
  }

  float torque = 0;
  if (cfg_.bounded && rel < cfg_.minPos - 0.25f) {
    // Past the low end: a stiff spring back, growing with the overshoot.
    float over = (centre(cfg_.minPos) - angle) / w;
    pos_ = cfg_.minPos;
    return clampf(cfg_.endStop * (0.5f + over * 1.5f) - velocity * 0.05f, -1, 1);
  }
  if (cfg_.bounded && rel > cfg_.maxPos + 0.25f) {
    float over = (angle - centre(cfg_.maxPos)) / w;
    pos_ = cfg_.maxPos;
    return clampf(-cfg_.endStop * (0.5f + over * 1.5f) - velocity * 0.05f, -1, 1);
  }
  if (cfg_.bounded) nearest = (int16_t)clampf(nearest, cfg_.minPos, cfg_.maxPos);
  pos_ = nearest;

  // Detent: a sine-shaped spring toward the notch centre (zero at the centre and at the
  // half-way point, strongest a quarter of a click out), plus a little damping.
  float err = centre(nearest) - angle;  // -w/2 .. w/2
  float strength = cfg_.detent;
  if (cfg_.offClick && (nearest == cfg_.minPos || nearest == cfg_.minPos + 1)) strength = fminf(1.0f, strength * 2.5f);
  torque = strength * sinf(err / w * 2.0f * (float)M_PI) * 0.6f;
  return clampf(torque - velocity * 0.01f, -1, 1);
}

}  // namespace shantyman
