#include "wxwatch.h"

#include "board_audio.h"

#include <Arduino.h>
#include <esp_adc/adc_continuous.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <atomic>
#include <mutex>

#include "config.h"
#include "si47xx.h"
#include "tuner.h"
#include "tuner_logic.h"
#include "wxsdr.h"
#include "mem.h"

namespace wxwatch {

static bool chipOk = false;
static Pref pref = Pref::Auto;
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

// The decoder, fed by whichever receiver is in use (the chip's ADC task or the SDR's task). Only
// one feeds at a time, but for a moment while the choice changes both can: the lock keeps them apart.
static shantyman::SameDemod* demod = nullptr;
static std::mutex demodMu;

void feedAudio(Source from, const int16_t* pcm, size_t n) {
  if (from != active() || !demod) return;
  std::lock_guard<std::mutex> l(demodMu);
  demod->push(pcm, n);
  std::string b;
  while (demod->pop(b)) {
    bursts++;
    log_i("wx watch: SAME burst %s", b.c_str());
    xSemaphoreTake(lock, portMAX_DELAY);
    voter.burst(b, nowMs.load());
    xSemaphoreGive(lock);
  }
}

// The audio: 12-bit samples around mid-supply into the decoder. VERIFY the result format (TYPE2 on
// the P4) and the level: the chip's line out is around 80 mV rms, a few hundred counts; the
// decoder only needs the tones above the noise, not a full-scale signal.
static void task(void*) {
  static uint8_t raw[1024];
  static int16_t pcm[256];
  for (;;) {
    uint32_t got = 0;
    if (adc_continuous_read(adc, raw, sizeof raw, &got, 200) != ESP_OK || !got) continue;
    size_t n = 0;
    for (uint32_t i = 0; i + SOC_ADC_DIGI_RESULT_BYTES <= got && n < 256; i += SOC_ADC_DIGI_RESULT_BYTES) {
      const adc_digi_output_data_t* p = (const adc_digi_output_data_t*)&raw[i];
      int v = p->type2.data;
      pcm[n++] = (int16_t)((v - 2048) * 16);
    }
    feedAudio(Source::Chip, pcm, n);
    boardaudio::feed(pcm, n);  // the live broadcast to the board's own speaker, in a power cut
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
  return xTaskCreatePinnedToCore(task, "wxwatch", 6144, nullptr, 2, nullptr, 0) == pdPASS;
}

// The chip's reference clock (config.h, PIN_WX_CLOCK): a square wave from the LED PWM timer, which
// the Arduino core runs from the 40 MHz crystal, so 2 MHz at 1 bit is a divider of exactly 10.
static bool clockOn = false;

static bool startClock() {
  if (clockOn) return true;
  if (PIN_WX_CLOCK < 0) return false;
  bool attached = ledcAttach(PIN_WX_CLOCK, WX_CLOCK_HZ, 1);
  if (!attached || !ledcWrite(PIN_WX_CLOCK, 1)) {  // 1 of 2: half duty
    log_w("wx watch: no %u Hz clock on GPIO %d for the receiver", (unsigned)WX_CLOCK_HZ, PIN_WX_CLOCK);
    if (attached) ledcDetach(PIN_WX_CLOCK);
    return false;
  }
  clockOn = true;
  log_i("wx watch: receiver clock %u Hz on GPIO %d", (unsigned)ledcReadFreq(PIN_WX_CLOCK), PIN_WX_CLOCK);
  return true;
}

static void stopClock() {
  if (!clockOn) return;
  ledcDetach(PIN_WX_CLOCK);
  clockOn = false;
}

// Back in reset, its clock stopped (no receiver, or not one that works here).
static bool chipGiveUp() {
  digitalWrite(PIN_WX_RESET, LOW);
  stopClock();
  return false;
}

static bool chipBegin() {
  if (PIN_WX_RESET < 0 || PIN_WX_AUDIO < 0 || PIN_WX_CLOCK < 0) return false;
  if (tuner::fitted() && tuner::address() == WX_RX_ADDR) {
    log_w("wx watch: the main receiver answered at 0x%02X: its SEN pin should be high", WX_RX_ADDR);
    return false;
  }
  pinMode(PIN_WX_RESET, OUTPUT);
  digitalWrite(PIN_WX_RESET, LOW);
  if (!startClock()) return false;  // running before the chip leaves reset
  delay(10);
  digitalWrite(PIN_WX_RESET, HIGH);
  delay(10);
  uint8_t up[] = {0x01, 0x03, 0x05};  // POWER_UP: clock on RCLK (no crystal), weather band receiver; analog audio out
  if (!cmd(up, sizeof up)) {
    log_i("wx watch: no second receiver");
    return chipGiveUp();
  }
  delay(10);
  uint8_t rv[] = {0x10}, r[9] = {0};  // GET_REV
  if (!cmd(rv, sizeof rv, r, sizeof r) || !si47xx::weatherBandPart(r[1])) {
    log_w("wx watch: Si47%02u at 0x%02X has no weather band", r[1], WX_RX_ADDR);
    return chipGiveUp();
  }
  // Its clock, before any tuning: REFCLK_FREQ (Hz, after the prescaler) and REFCLK_PRESCALE (from
  // the RCLK pin: bit 12 clear)
  if (!si47xx::setProperty(WX_RX_ADDR, 0x0201, (uint16_t)(WX_CLOCK_HZ / WX_CLOCK_PRESCALE)) ||
      !si47xx::setProperty(WX_RX_ADDR, 0x0202, WX_CLOCK_PRESCALE)) {
    log_w("wx watch: the receiver didn't take its clock setting");
    return chipGiveUp();
  }
  // RX_VOLUME: the main receiver's line level, as it also feeds the WiiM (plenty for the ADC)
  si47xx::setProperty(WX_RX_ADDR, 0x4000, TUNER_VOLUME);
  si47xx::setProperty(WX_RX_ADDR, 0x4001, 0);   // RX_HARD_MUTE: off
  if (!startAudio()) return chipGiveUp();
  chipOk = true;
  log_i("wx watch: Si47%02u at 0x%02X watching the weather band", r[1], WX_RX_ADDR);
  return true;
}

bool begin() {
  lock = xSemaphoreCreateMutex();
  mem::mustStart(lock, "weather watch (lock)");
  static shantyman::SameDemod d(16000);  // both kinds deliver 16 kHz audio
  demod = &d;
  if (PIN_WX_ROUTE >= 0) {
    pinMode(PIN_WX_ROUTE, OUTPUT);
    digitalWrite(PIN_WX_ROUTE, LOW);  // the main receiver
  }
  bool chip = chipBegin();
  bool sdr = wxsdr::built() && wxsdr::begin();
  return chip || sdr;
}

void setPref(Pref p) { pref = p; }
Source active() {
  bool s = wxsdr::streaming();
  if (pref == Pref::Sdr) return s ? Source::Sdr : Source::None;
  if (pref == Pref::Chip) return chipOk ? Source::Chip : Source::None;
  return s ? Source::Sdr : chipOk ? Source::Chip : Source::None;
}
const char* name(Source s) { return s == Source::Sdr ? "USB SDR" : s == Source::Chip ? "Si4743" : ""; }
bool chipFitted() { return chipOk; }
const char* sdrStatus() { return wxsdr::status(); }
bool fitted() { return active() != Source::None; }
bool canPlay() {
  Source s = active();
  return s == Source::Chip || (s == Source::Sdr && PIN_WX_DAC_DOUT >= 0);
}

static bool chipTune(uint32_t khz, bool force = false) {
  if (!chipOk || khz < 162400 || khz > 162550) return false;
  if (khz == at && !force) return true;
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

bool tune(uint32_t khz) {
  wxsdr::tune(khz);  // its task tunes (or starts) when it can
  bool c = chipTune(khz);
  return c || wxsdr::built();
}

uint32_t khz() {
  switch (active()) {
    case Source::Sdr: return wxsdr::khz();
    case Source::Chip: return at;
    default: return 0;
  }
}

// The live broadcast: the audio switch to the weather receiver (the chip's line out or the SDR's
// DAC: whichever is wired there), and the SDR plays into its DAC.
void route(bool on) {
  bool live = on && fitted();
  if (PIN_WX_ROUTE >= 0) digitalWrite(PIN_WX_ROUTE, live ? HIGH : LOW);
  wxsdr::route(live && active() == Source::Sdr);
}

static uint32_t chipStrongest() {
  if (!chipOk) return 0;
  uint32_t best = 0;
  uint8_t bestRssi = 0;
  for (int ch = 1; ch <= 7; ch++) {
    uint32_t k = shantyman::wbChannelKhz(ch);
    if (!chipTune(k, true)) return 0;
    delay(150);
    uint8_t q[] = {0x53, 0x01}, r[6] = {0};  // WB_RSQ_STATUS
    if (cmd(q, sizeof q, r, sizeof r) && r[4] > bestRssi) bestRssi = r[4], best = k;
  }
  if (best) chipTune(best, true);
  return bestRssi >= 15 ? best : 0;
}

uint32_t strongest() {
  switch (active()) {
    case Source::Sdr: return wxsdr::strongest();
    case Source::Chip: return chipStrongest();
    default: return 0;
  }
}

void loop(uint32_t now) {
  nowMs = now;
  if (!chipOk || now - lastPoll < 500) return;
  lastPoll = now;
  uint8_t q[] = {0x53, 0x01}, rq[6] = {0};  // WB_RSQ_STATUS
  if (cmd(q, sizeof q, rq, sizeof rq)) sigRssi = rq[4], sigSnr = rq[5];
  uint8_t a[] = {0x55, 0x01}, ra[3] = {0};  // WB_ASQ_STATUS: bit 0 of the third byte = 1050 Hz tone
  if (cmd(a, sizeof a, ra, sizeof ra)) toneOn = ra[2] & 1;
}

bool tone() {
  switch (active()) {
    case Source::Sdr: return wxsdr::tone();
    case Source::Chip: return toneOn;
    default: return false;
  }
}
int signalDb() { return active() == Source::Sdr ? (int)wxsdr::channelDb() : sigRssi; }
uint32_t burstsHeard() { return bursts.load(); }

bool take(shantyman::SameMessage& m, uint32_t now) {
  if (!lock) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  bool got = voter.take(m, now);
  xSemaphoreGive(lock);
  return got;
}

}  // namespace wxwatch
