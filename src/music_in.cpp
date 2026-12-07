#include "music_in.h"

#include <Arduino.h>
#include <ESP_I2S.h>
#include <driver/gpio.h>

#include "config.h"
#include "mem.h"

namespace music {

static I2SClass i2s;
static shantyman::MusicAnalyzer analyzer(MUSIC_SAMPLE_RATE);
static shantyman::MusicFeatures shared;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

static void task(void*) {
  static int32_t buf[2 * 256];  // 256 stereo frames = 16 ms at 16 kHz
  for (;;) {
    size_t got = i2s.readBytes((char*)buf, sizeof buf);
    if (got < 8) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    analyzer.process(buf, got / 8);
    portENTER_CRITICAL(&mux);
    shared = analyzer.features();
    portEXIT_CRITICAL(&mux);
  }
}

void begin() {
  i2s.setPins(PIN_I2S_BCK, PIN_I2S_LRCK, -1, PIN_I2S_DIN, PIN_I2S_MCLK);
  if (!i2s.begin(I2S_MODE_STD, MUSIC_SAMPLE_RATE, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO)) {
    Serial.println("music: I2S start failed");
    return;
  }
  // With no ADC fitted the data line would float and look like sound; hold it low instead.
  gpio_pulldown_en((gpio_num_t)PIN_I2S_DIN);
  mem::mustStart(xTaskCreatePinnedToCore(task, "music", 4096, nullptr, 3, nullptr, 0) == pdPASS, "music input (task)");
}

shantyman::MusicFeatures features() {
  portENTER_CRITICAL(&mux);
  shantyman::MusicFeatures f = shared;
  portEXIT_CRITICAL(&mux);
  return f;
}

}  // namespace music
