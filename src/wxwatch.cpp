#include "wxwatch.h"

#include <Arduino.h>
#include <esp_adc/adc_continuous.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <atomic>

#include "config.h"
#include "si47xx.h"
#include "tuner.h"
#include "tuner_logic.h"

namespace wxwatch {

static bool ok = false;
static uint32_t at = 0;
static bool toneOn = false;
static uint8_t sigRssi = 0, sigSnr = 0;
static uint32_t lastPoll = 0;

static adc_continuous_handle_t adc = nullptr;
static SemaphoreHandle_t lock = nullptr;
static shantyman::SameVoter voter;
static std::atomic<uint32_t> bursts{0};
static std::atomic<uint32_t> nowMs{0};

static bool cmd(const uint8_t* c, size_t n, uint8_t* r = nullptr, size_t rn = 0) { return si47xx::command(WX_RX_ADDR, c, n, r, rn); }

// The audio: 12-bit samples around mid-supply into the decoder. VERIFY the result format (TYPE2 on
// the P4) and the level: the chip's line out is around 80 mV rms, a few hundred counts; the
// decoder only needs the tones above the noise, not a full-scale signal.
static void task(void*) {
  static uint8_t raw[1024];
  static int16_t pcm[256];
  shantyman::SameDemod demod(WX_AUDIO_RATE);
  for (;;) {
    uint32_t got = 0;
    if (adc_continuous_read(adc, raw, sizeof raw, &got, 200) != ESP_OK || !got) continue;
    size_t n = 0;
    for (uint32_t i = 0; i + SOC_ADC_DIGI_RESULT_BYTES <= got && n < 256; i += SOC_ADC_DIGI_RESULT_BYTES) {
      const adc_digi_output_data_t* p = (const adc_digi_output_data_t*)&raw[i];
      int v = p->type2.data;
      pcm[n++] = (int16_t)((v - 2048) * 16);
    }
    demod.push(pcm, n);
    std::string b;
    while (demod.pop(b)) {
      bursts++;
      log_i("wx watch: SAME burst %s", b.c_str());
      xSemaphoreTake(lock, portMAX_DELAY);
      voter.burst(b, nowMs.load());
      xSemaphoreGive(lock);
    }
  }
}

static bool startAudio() {
  adc_unit_t unit;
  adc_channel_t ch;
  if (adc_continuous_io_to_channel(PIN_WX_AUDIO, &unit, &ch) != ESP_OK) {
    log_w("wx watch: GPIO %d isn't an ADC pin", PIN_WX_AUDIO);
    return false;
  }
  adc_continuous_handle_cfg_t hc = {};
  hc.max_store_buf_size = 4096;
  hc.conv_frame_size = 1024;
  if (adc_continuous_new_handle(&hc, &adc) != ESP_OK) return false;
  adc_digi_pattern_config_t pat = {};
  pat.atten = ADC_ATTEN_DB_12;
  pat.channel = ch;
  pat.unit = unit;
  pat.bit_width = 12;
  adc_continuous_config_t cc = {};
  cc.pattern_num = 1;
  cc.adc_pattern = &pat;
  cc.sample_freq_hz = WX_AUDIO_RATE;
  cc.conv_mode = unit == ADC_UNIT_1 ? ADC_CONV_SINGLE_UNIT_1 : ADC_CONV_SINGLE_UNIT_2;
  cc.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
  if (adc_continuous_config(adc, &cc) != ESP_OK || adc_continuous_start(adc) != ESP_OK) {
    log_w("wx watch: continuous sampling won't start on GPIO %d", PIN_WX_AUDIO);
    adc_continuous_deinit(adc);
    adc = nullptr;
    return false;
  }
  lock = xSemaphoreCreateMutex();
  return xTaskCreatePinnedToCore(task, "wxwatch", 6144, nullptr, 2, nullptr, 0) == pdPASS;
}

bool begin() {
  if (PIN_WX_RESET < 0 || PIN_WX_AUDIO < 0) return false;
  if (tuner::fitted() && tuner::address() == WX_RX_ADDR) {
    log_w("wx watch: the main receiver answered at 0x%02X: its SEN pin should be high", WX_RX_ADDR);
    return false;
  }
  if (PIN_WX_ROUTE >= 0) {
    pinMode(PIN_WX_ROUTE, OUTPUT);
    digitalWrite(PIN_WX_ROUTE, LOW);  // the main receiver
  }
  pinMode(PIN_WX_RESET, OUTPUT);
  digitalWrite(PIN_WX_RESET, LOW);
  delay(10);
  digitalWrite(PIN_WX_RESET, HIGH);
  delay(10);
  uint8_t up[] = {0x01, 0x13, 0x05};  // POWER_UP: crystal, weather band receiver; analog audio out
  if (!cmd(up, sizeof up)) {
    log_i("wx watch: no second receiver");
    digitalWrite(PIN_WX_RESET, LOW);
    return false;
  }
  delay(500);  // the crystal settles
  uint8_t rv[] = {0x10}, r[9] = {0};  // GET_REV
  if (!cmd(rv, sizeof rv, r, sizeof r) || !si47xx::weatherBandPart(r[1])) {
    log_w("wx watch: Si47%02u at 0x%02X has no weather band", r[1], WX_RX_ADDR);
    digitalWrite(PIN_WX_RESET, LOW);
    return false;
  }
  // RX_VOLUME: the main receiver's line level, as it also feeds the WiiM (plenty for the ADC)
  si47xx::setProperty(WX_RX_ADDR, 0x4000, TUNER_VOLUME);
  si47xx::setProperty(WX_RX_ADDR, 0x4001, 0);   // RX_HARD_MUTE: off
  if (!startAudio()) {
    digitalWrite(PIN_WX_RESET, LOW);
    return false;
  }
  ok = true;
  log_i("wx watch: Si47%02u at 0x%02X watching the weather band", r[1], WX_RX_ADDR);
  return true;
}

bool fitted() { return ok; }

bool tune(uint32_t khz) {
  if (!ok || khz < 162400 || khz > 162550) return false;
  uint16_t u = shantyman::wbUnits(khz);
  uint8_t t[] = {0x50, 0x00, (uint8_t)(u >> 8), (uint8_t)(u & 0xFF)};  // WB_TUNE_FREQ
  if (!cmd(t, sizeof t)) return false;
  for (int i = 0; i < 60; i++) {  // seek/tune complete
    uint8_t g[] = {0x14}, s[1] = {0};
    if (cmd(g, sizeof g, s, 1) && (s[0] & 0x01)) break;
    delay(5);
  }
  uint8_t ts[] = {0x52, 0x01}, tr[6] = {0};  // WB_TUNE_STATUS (clears STC)
  cmd(ts, sizeof ts, tr, sizeof tr);
  at = khz;
  toneOn = false;
  sigRssi = sigSnr = 0;
  return true;
}

uint32_t khz() { return ok ? at : 0; }

void route(bool on) {
  if (PIN_WX_ROUTE >= 0) digitalWrite(PIN_WX_ROUTE, on && ok ? HIGH : LOW);
}

uint32_t strongest() {
  if (!ok) return 0;
  uint32_t best = 0;
  uint8_t bestRssi = 0;
  for (int ch = 1; ch <= 7; ch++) {
    uint32_t k = shantyman::wbChannelKhz(ch);
    if (!tune(k)) return 0;
    delay(150);
    uint8_t q[] = {0x53, 0x01}, r[6] = {0};  // WB_RSQ_STATUS
    if (cmd(q, sizeof q, r, sizeof r) && r[4] > bestRssi) bestRssi = r[4], best = k;
  }
  if (best) tune(best);
  return bestRssi >= 15 ? best : 0;
}

void loop(uint32_t now) {
  nowMs = now;
  if (!ok || now - lastPoll < 500) return;
  lastPoll = now;
  uint8_t q[] = {0x53, 0x01}, rq[6] = {0};  // WB_RSQ_STATUS
  if (cmd(q, sizeof q, rq, sizeof rq)) sigRssi = rq[4], sigSnr = rq[5];
  uint8_t a[] = {0x55, 0x01}, ra[3] = {0};  // WB_ASQ_STATUS: bit 0 of the third byte = 1050 Hz tone
  if (cmd(a, sizeof a, ra, sizeof ra)) toneOn = ra[2] & 1;
}

bool tone() { return ok && toneOn; }
uint8_t rssi() { return sigRssi; }
uint8_t snr() { return sigSnr; }
uint32_t burstsHeard() { return bursts.load(); }

bool take(shantyman::SameMessage& m, uint32_t now) {
  if (!ok) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  bool got = voter.take(m, now);
  xSemaphoreGive(lock);
  return got;
}

}  // namespace wxwatch
