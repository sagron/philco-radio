#include "board_audio.h"

#include <ESP_I2S.h>
#include <Wire.h>
#include <freertos/stream_buffer.h>

#include <atomic>
#include <cmath>

#include "config.h"
#include "mem.h"

namespace boardaudio {

static constexpr uint32_t RATE = WX_AUDIO_RATE;  // 16 kHz: the weather receiver's sample rate
static I2SClass i2s;
static bool started = false, codecOk = false;
static StreamBufferHandle_t liveBuf = nullptr;
static TaskHandle_t task = nullptr;
static std::atomic<bool> liveOn{false};
static std::atomic<int> toneLeft{0};  // samples of the alert tone still to play
static std::atomic<bool> stopNow{false};
static std::atomic<bool> busy{false};

// ---------- the ES8311 codec, on the shared I2C bus. The register values are those of Espressif's
// es8311 driver (esp-bsp, Apache-2.0) for a slave codec on 16-bit I2S with MCLK = 256 x the rate,
// which at any rate uses the same dividers (16 kHz: a 4.096 MHz MCLK).
static bool wr(uint8_t reg, uint8_t v) {
  Wire.beginTransmission(CODEC_ADDR);
  Wire.write(reg);
  Wire.write(v);
  return Wire.endTransmission() == 0;
}
static bool rd(uint8_t reg, uint8_t& v) {
  Wire.beginTransmission(CODEC_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(CODEC_ADDR, (uint8_t)1) != 1) return false;
  v = Wire.read();
  return true;
}

static bool codecInit() {
  uint8_t v = 0;
  bool ok = wr(0x00, 0x1F);  // reset
  delay(20);
  ok = ok && wr(0x00, 0x00) && wr(0x00, 0x80);  // power on
  ok = ok && wr(0x01, 0x3F);                     // every clock on, MCLK from its pin
  ok = ok && rd(0x02, v) && wr(0x02, v & 0x07);  // pre-divider 1, multiplier x1
  ok = ok && wr(0x03, 0x10) && wr(0x04, 0x10);   // single speed; ADC and DAC oversampling
  ok = ok && wr(0x05, 0x00);                     // ADC and DAC clock dividers 1
  ok = ok && rd(0x06, v) && wr(0x06, (v & 0xC0) | 0x03);  // BCLK not inverted; its divider (master mode only)
  ok = ok && rd(0x07, v) && wr(0x07, v & 0xC0) && wr(0x08, 0xFF);  // LRCK = MCLK / 256
  ok = ok && rd(0x00, v) && wr(0x00, v & 0xBF);  // slave serial port
  ok = ok && wr(0x09, 0x0C) && wr(0x0A, 0x0C);   // 16-bit I2S in and out
  ok = ok && wr(0x0D, 0x01) && wr(0x0E, 0x02);   // analog and the ADC modulator up
  ok = ok && wr(0x12, 0x00) && wr(0x13, 0x10);   // DAC up, output to the headphone driver
  ok = ok && wr(0x1C, 0x6A) && wr(0x37, 0x08);   // ADC equaliser bypassed, DC offset off; DAC equaliser bypassed
  ok = ok && rd(0x31, v) && wr(0x31, v & ~0x60);  // unmuted
  return ok;
}

// 0-100 to the DAC's volume (0.5 dB a step, 0xBF = 0 dB): 100 is 0 dB, each point below 0.4 dB less.
static void setVolume(int volume) {
  if (!codecOk) return;
  volume = constrain(volume, 0, 100);
  int reg = volume ? 0xBF - (100 - volume) * 4 / 5 : 0;
  wr(0x32, (uint8_t)constrain(reg, 0, 0xBF));
}

// From the main task (it shares the I2C bus with everything else): the I2S line first, so the codec
// has its clock, then the codec.
static bool start() {
  if (started) return codecOk;
  started = true;
  Wire.beginTransmission(CODEC_ADDR);
  if (Wire.endTransmission() != 0) {
    log_w("board audio: no codec at 0x%02X", CODEC_ADDR);
    return false;
  }
  i2s.setPins(PIN_CODEC_BCLK, PIN_CODEC_WS, PIN_CODEC_DOUT, -1, PIN_CODEC_MCLK);
  if (!i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
    log_w("board audio: I2S start failed");
    return false;
  }
  delay(5);
  codecOk = codecInit();
  if (!codecOk) {
    log_w("board audio: codec setup failed");
    return false;
  }
  log_i("board audio: ready (ES8311, %lu Hz)", (unsigned long)RATE);
  return true;
}

// ---------- what plays
// The alert tone: 853 + 960 Hz together (the attention signal's pair), three beeps of half a second
// with a fifth of a second between, each faded in and out over 10 ms so it doesn't click.
static constexpr int BEEP = RATE / 2, GAP = RATE / 5, TONE_LEN = 3 * BEEP + 2 * GAP;
static int16_t toneSample(int i) {
  int inBeep = i % (BEEP + GAP);
  if (inBeep >= BEEP) return 0;
  float t = (float)i / RATE;
  float ramp = 1.0f, edge = RATE / 100.0f;
  if (inBeep < edge) ramp = inBeep / edge;
  else if (BEEP - inBeep < edge) ramp = (BEEP - inBeep) / edge;
  float s = 0.35f * sinf(2 * PI * 853 * t) + 0.35f * sinf(2 * PI * 960 * t);
  return (int16_t)(s * ramp * 32767);
}

// The broadcast as the ADC hands it over: a few thousand counts around a small offset. A DC blocker,
// then 12 dB up (the receiver's line out is about 80 mV), held inside full scale.
static float dcX = 0, dcY = 0;
static int16_t shape(int16_t x) {
  float y = x - dcX + 0.995f * dcY;
  dcX = x;
  dcY = y;
  float g = y * 4.0f;
  return (int16_t)(g > 32000 ? 32000 : g < -32000 ? -32000 : g);
}

static void taskFn(void*) {
  static int16_t buf[256];
  uint32_t quietSince = 0;
  bool ampOn = false;
  for (;;) {
    if (stopNow.exchange(false)) {
      toneLeft = 0;
      if (liveBuf) xStreamBufferReset(liveBuf);
    }
    size_t n = 0;
    int left = toneLeft.load();
    if (left > 0) {
      int at = TONE_LEN - left;
      n = left < 256 ? left : 256;
      for (size_t i = 0; i < n; i++) buf[i] = toneSample(at + (int)i);
      toneLeft -= (int)n;
    } else if (liveOn && liveBuf) {
      size_t got = xStreamBufferReceive(liveBuf, buf, sizeof buf, pdMS_TO_TICKS(40));
      n = got / sizeof(int16_t);
      for (size_t i = 0; i < n; i++) buf[i] = shape(buf[i]);
    }
    bool sound = n > 0;
    if (sound) quietSince = 0;
    else if (!quietSince) quietSince = millis() | 1;
    // The amp on while there's sound, off half a second after it stops (it hisses a little, and draws).
    if (sound && !ampOn) {
      digitalWrite(PIN_SPEAKER_AMP, HIGH);
      ampOn = true;
    } else if (!sound && ampOn && millis() - quietSince > 500) {
      digitalWrite(PIN_SPEAKER_AMP, LOW);
      ampOn = false;
    }
    busy = sound || toneLeft > 0;
    if (sound) {
      i2s.write((const uint8_t*)buf, n * sizeof(int16_t));  // blocks while the DMA plays the last block
    } else if (ampOn) {
      memset(buf, 0, sizeof buf);
      i2s.write((const uint8_t*)buf, sizeof buf);  // silence until the amp goes off, so it doesn't pop
    } else {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(liveOn ? 20 : 500));
    }
  }
}

void begin() {
  pinMode(PIN_SPEAKER_AMP, OUTPUT);
  digitalWrite(PIN_SPEAKER_AMP, LOW);
}

static bool ensure(int volume) {
  if (!start()) return false;
  setVolume(volume);
  if (!liveBuf) {
    liveBuf = xStreamBufferCreate(RATE * sizeof(int16_t) / 2, sizeof(int16_t) * 64);  // half a second
    mem::mustStart(liveBuf, "board audio (buffer)");
  }
  if (!task) mem::mustStart(xTaskCreatePinnedToCore(taskFn, "baudio", 4096, nullptr, 3, &task, 0) == pdPASS, "board audio (task)");
  return true;
}

static bool seen = false;
bool probe() {
  Wire.beginTransmission(CODEC_ADDR);
  seen = Wire.endTransmission() == 0;
  return seen;
}

bool present() { return seen || codecOk; }

void alert(int volume) {
  if (!ensure(volume)) return;
  stopNow = false;
  toneLeft = TONE_LEN;
  xTaskNotifyGive(task);
}

void live(bool on, int volume) {
  if (on && !ensure(volume)) return;
  if (on && !liveOn && liveBuf) xStreamBufferReset(liveBuf);
  liveOn = on;
  if (task) xTaskNotifyGive(task);
}

void feed(const int16_t* pcm, size_t n) {
  if (!liveOn || !liveBuf || !n) return;
  xStreamBufferSend(liveBuf, pcm, n * sizeof(int16_t), 0);  // full: the newest samples are dropped
}

void stop() {
  liveOn = false;
  stopNow = true;
  if (task) xTaskNotifyGive(task);
}

bool playing() { return busy || toneLeft > 0 || liveOn; }

}  // namespace boardaudio
