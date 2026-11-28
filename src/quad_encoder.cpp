#include "quad_encoder.h"

#include <soc/gpio_reg.h>

// Index = (previous AB << 2) | current AB. Valid transitions give +1/-1; invalid (both
// lines changed at once, i.e. a missed edge or bounce) give 0.
static const int8_t DRAM_ATTR TRANSITION[16] = {0, -1, 1, 0, 1, 0, 0, -1,
                                               -1, 0, 0, 1, 0, 1, -1, 0};

void QuadEncoder::begin(int pinA, int pinB) {
  pinA_ = pinA;
  pinB_ = pinB;
  if (pinA >= 32 || pinB >= 32) log_e("QuadEncoder pins must be GPIO 0-31");
  maskA_ = 1UL << (pinA & 31);
  maskB_ = 1UL << (pinB & 31);
  pinMode(pinA_, INPUT_PULLUP);
  pinMode(pinB_, INPUT_PULLUP);
  state_ = (digitalRead(pinA_) << 1) | digitalRead(pinB_);
  attachInterruptArg(digitalPinToInterrupt(pinA_), isr, this, CHANGE);
  attachInterruptArg(digitalPinToInterrupt(pinB_), isr, this, CHANGE);
}

void IRAM_ATTR QuadEncoder::isr(void* arg) {
  QuadEncoder* e = static_cast<QuadEncoder*>(arg);
  // Read the input register directly: digitalRead() lives in flash and isn't safe in an
  // ISR that can fire while the flash cache is disabled (settings saves, OTA).
  uint32_t in = REG_READ(GPIO_IN_REG);
  uint8_t ab = ((in & e->maskA_) ? 2 : 0) | ((in & e->maskB_) ? 1 : 0);
  uint8_t idx = ((e->state_ & 3) << 2) | ab;
  e->count_ += TRANSITION[idx];
  e->state_ = ab;
}
