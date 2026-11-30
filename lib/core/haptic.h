#pragma once
// Haptic knob behaviour, shared by the knob controllers (ESP32-C3, one per knob) and the
// main ESP32. Pure logic: no hardware, host-tested.
//
// A knob has logical positions minPos..maxPos, one per click, `width` radians apart.
// Position p sits at shaft angle zero + (p - minPos) * width, so the knob's arrow always
// points at the same place for the same value. The motor makes the feel:
//  - detents: a spring toward the nearest position's centre (strength = detent torque),
//  - end stops: a stiff spring past minPos/maxPos,
//  - an "off click" (optional): position minPos is a separate notch with a firmer click,
//    like the original OFF-ON-TONE switch,
//  - moves: the main ESP32 can send the knob to a position (app changed the volume),
//    and the motor turns it there; grabbing the knob stops the move.
#include <stdint.h>

namespace shantyman {

struct HapticConfig {
  int16_t minPos = 0, maxPos = 0;  // minPos == maxPos and !bounded: free spinning, clicks only
  bool bounded = true;              // false: no end stops (positions run on forever)
  float width = 0.1047f;            // radians per click (6 degrees)
  float detent = 0.4f;              // 0..1 click strength
  float endStop = 1.0f;             // 0..1 end-stop strength
  bool offClick = false;            // minPos is an "off" notch with a firmer click
};

class Haptic {
 public:
  void configure(const HapticConfig& c, float shaftAngle);
  // Calibrate: the knob's arrow points at minPos right now.
  void setZero(float shaftAngle);
  float zero() const { return zero_; }
  void setZeroValue(float z) { zero_ = z; }

  // Send the knob to a position (clamped to the range). The motor turns it there.
  void moveTo(int16_t pos);
  bool moving() const { return moving_; }

  // One control step: shaft angle (rad) and speed (rad/s) in, motor torque out (-1..1,
  // scaled to the motor's limit by the caller). Updates position().
  float update(float angle, float velocity);

  int16_t position() const { return pos_; }
  const HapticConfig& config() const { return cfg_; }

 private:
  float centre(int16_t p) const { return zero_ + (float)(p - cfg_.minPos) * cfg_.width; }
  HapticConfig cfg_;
  float zero_ = 0;
  int16_t pos_ = 0;
  bool moving_ = false;
  int16_t target_ = 0;
};

}  // namespace shantyman
