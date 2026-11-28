#pragma once
// Interrupt-driven quadrature decoder for hand-turned rotary encoders (EC11).
// Uses a Gray-code state table, so contact bounce produces +1/-1 pairs that cancel
// instead of false counts. No dependency on the ESP-IDF pulse-counter driver.
#include <Arduino.h>

class QuadEncoder {
 public:
  void begin(int pinA, int pinB);
  int32_t count() const { return count_; }  // 4 counts per detent on an EC11

 private:
  static void IRAM_ATTR isr(void* arg);
  int pinA_ = -1, pinB_ = -1;
  uint32_t maskA_ = 0, maskB_ = 0;  // pins must be GPIO 0-31 (true for all encoder pins)
  volatile uint8_t state_ = 0;
  volatile int32_t count_ = 0;
};
