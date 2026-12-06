#include "wxsdr.h"

#include "config.h"

#if defined(SHANTYMAN_SDR) && SHANTYMAN_SDR && __has_include(<esp_rtl_sdr.h>)
#define WXSDR_ON 1
#include <Arduino.h>
#include <ESP_I2S.h>
#include <esp_rtl_sdr.h>

#include <algorithm>
#include <atomic>
#include <vector>

#include "nbfm.h"
#include "tuner_logic.h"
#include "wxwatch.h"
#endif

namespace wxsdr {

#ifndef WXSDR_ON
bool built() { return false; }
bool begin() { return false; }
bool streaming() { return false; }
const char* status() { return "not in this firmware"; }
void tune(uint32_t) {}
uint32_t khz() { return 0; }
uint32_t strongest() { return 0; }
bool tone() { return false; }
float channelDb() { return -100; }
void route(bool) {}
#else

// The SDR sits a quarter of its sample rate below the channel, so its DC spike stays out.
static const uint32_t RATE = 256000;
static const int32_t OFFSET = 64000;

static esp_rtl_sdr_handle_t sdr = nullptr;
static std::atomic<bool> ready{false}, gone{false}, live{false}, toneOn{false}, routed{false};
static std::atomic<uint32_t> want{0}, now{0};  // the channel (kHz) asked for / tuned
static std::atomic<float> chDb{-100};
static std::atomic<int> scanReq{0};  // 1: scan asked, 2: done
static std::atomic<uint32_t> scanBest{0};
static char product[48] = "";
static const char* state = "waiting for the dongle";
static I2SClass dac;
static bool dacOk = false;

static void onEvent(esp_rtl_sdr_event_t ev, const void*, void*) {
  if (ev == ESP_RTL_SDR_EVT_READY) ready = true;
  if (ev == ESP_RTL_SDR_EVT_DISCONNECTED || ev == ESP_RTL_SDR_EVT_ERROR) gone = true;
}

static uint32_t centreHz(uint32_t khzWanted) { return khzWanted * 1000 - OFFSET; }

static void task(void*) {
  static uint8_t iq[16384];
  std::vector<int16_t> audio;
  audio.reserve(1024);
  shantyman::NbfmDemod fm(RATE, OFFSET);
  shantyman::ToneDetector td(shantyman::NbfmDemod::AUDIO_RATE, 1050);
  uint32_t lastTry = 0;
  for (;;) {
    if (!live) {
      if (gone.exchange(false)) ready = false;
      uint32_t k = want.load();
      if (!k || (!ready && millis() - lastTry < 3000)) {
        vTaskDelay(pdMS_TO_TICKS(200));
        continue;
      }
      lastTry = millis();
      esp_err_t e = esp_rtl_sdr_start_hz(sdr, centreHz(k), RATE);
      if (e != ESP_OK) {
        state = e == ESP_RTL_SDR_ERR_NO_DEVICE ? "waiting for the dongle" : "the dongle didn't start";
        vTaskDelay(pdMS_TO_TICKS(500));
        continue;
      }
      esp_rtl_sdr_device_info_t info = {};
      if (esp_rtl_sdr_get_device_info(sdr, &info) == ESP_OK && info.product[0]) strlcpy(product, info.product, sizeof product);
      else strlcpy(product, "RTL-SDR", sizeof product);
      state = product;
      now = k;
      live = true;
      log_i("wx sdr: %s streaming on %lu kHz", product, (unsigned long)k);
    }
    if (gone.exchange(false)) {
      esp_rtl_sdr_stop(sdr, 1000);
      live = false;
      ready = false;
      toneOn = false;
      state = "waiting for the dongle";
      log_w("wx sdr: the dongle went away");
      continue;
    }
    if (scanReq == 1) {  // the clearest channel: listen to each for a moment
      uint32_t best = 0;
      float bestDb = -100;
      for (int ch = 1; ch <= 7; ch++) {
        uint32_t k = shantyman::wbChannelKhz(ch);
        esp_rtl_sdr_retune_hz(sdr, centreHz(k));
        shantyman::NbfmDemod probe(RATE, OFFSET);
        uint32_t t0 = millis();
        while (millis() - t0 < 600) {  // 0.6 s each: the level settles over half a second
          size_t n = 0;
          if (esp_rtl_sdr_read(sdr, iq, sizeof iq, 200, &n) == ESP_OK) {
            audio.clear();
            probe.push(iq, n, audio);
          }
        }
        if (probe.channelDb() > bestDb) bestDb = probe.channelDb(), best = k;
      }
      scanBest = bestDb > -45 ? best : 0;  // VERIFY the threshold on the bench
      esp_rtl_sdr_retune_hz(sdr, centreHz(want.load()));
      now = want.load();
      scanReq = 2;
    }
    uint32_t k = want.load();
    if (k && k != now.load()) {
      if (esp_rtl_sdr_retune_hz(sdr, centreHz(k)) == ESP_OK) now = k;
    }
    size_t n = 0;
    esp_err_t e = esp_rtl_sdr_read(sdr, iq, sizeof iq, 500, &n);
    if (e == ESP_RTL_SDR_ERR_NOT_STREAMING || e == ESP_RTL_SDR_ERR_NO_DEVICE) {
      gone = true;
      continue;
    }
    if (e != ESP_OK || !n) continue;
    audio.clear();
    fm.push(iq, n, audio);
    chDb = fm.channelDb();
    td.push(audio.data(), audio.size());
    toneOn = td.on();
    wxwatch::feedAudio(wxwatch::Source::Sdr, audio.data(), audio.size());
    if (routed && dacOk && audio.size()) {  // mono to both channels of the DAC
      static int16_t st[2048];
      size_t m = std::min(audio.size(), sizeof st / sizeof st[0] / 2);
      for (size_t i = 0; i < m; i++) st[2 * i] = st[2 * i + 1] = audio[i];
      dac.write((uint8_t*)st, m * 4);
    }
  }
}

bool built() { return true; }

bool begin() {
  esp_rtl_sdr_config_t cfg;
  esp_rtl_sdr_config_default(&cfg);
  cfg.event_cb = onEvent;
  cfg.delivery_mode = ESP_RTL_SDR_DELIVERY_READ;
  esp_err_t e = esp_rtl_sdr_install(&cfg, &sdr);
  if (e != ESP_OK || !sdr) {
    state = esp_rtl_sdr_usb_safe_mode_active() ? "USB host off after a fault (restart to retry)" : "USB host didn't start";
    log_w("wx sdr: install: %s", esp_rtl_sdr_err_to_name(e));
    return false;
  }
  if (PIN_WX_DAC_BCK >= 0 && PIN_WX_DAC_WS >= 0 && PIN_WX_DAC_DOUT >= 0) {
    dac.setPins(PIN_WX_DAC_BCK, PIN_WX_DAC_WS, PIN_WX_DAC_DOUT);
    dacOk = dac.begin(I2S_MODE_STD, shantyman::NbfmDemod::AUDIO_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    if (!dacOk) log_w("wx sdr: the DAC (I2S) didn't start");
  }
  return xTaskCreatePinnedToCore(task, "wxsdr", 8192, nullptr, 3, nullptr, 1) == pdPASS;
}

bool streaming() { return live.load(); }
const char* status() { return state; }
void tune(uint32_t k) {
  if (k >= 162400 && k <= 162550) want = k;
}
uint32_t khz() { return live ? now.load() : 0; }
bool tone() { return live && toneOn; }
float channelDb() { return live ? chDb.load() : -100; }
void route(bool on) { routed = on; }

uint32_t strongest() {
  if (!live) return 0;
  scanReq = 1;
  uint32_t t0 = millis();
  while (scanReq != 2 && millis() - t0 < 8000) delay(50);
  scanReq = 0;
  return scanBest.load();
}
#endif

}  // namespace wxsdr
