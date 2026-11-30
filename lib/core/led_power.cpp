#include "led_power.h"

namespace shantyman {

static constexpr uint32_t MA_PER_CHANNEL_FULL = 20;  // mA at level 255
static constexpr uint32_t MA_IDLE_PER_LED = 1;

uint32_t ledCurrentMa(const uint8_t* bytes, size_t leds, int channels) {
  uint32_t sum = 0;
  for (size_t i = 0; i < leds * channels; i++) sum += bytes[i];
  return sum * MA_PER_CHANNEL_FULL / 255 + leds * MA_IDLE_PER_LED;
}

float ledPowerScale(const uint8_t* bytes, size_t leds, uint32_t budgetMa, int channels) {
  uint32_t idle = leds * MA_IDLE_PER_LED, total = ledCurrentMa(bytes, leds, channels);
  if (total <= budgetMa || total <= idle) return 1.0f;
  if (budgetMa <= idle) return 0.0f;
  return float(budgetMa - idle) / float(total - idle);
}

}  // namespace shantyman
