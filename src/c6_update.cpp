// The Wi-Fi co-processor (the ESP32-C6 beside the P4) runs its own firmware (ESP-Hosted). Each
// build of the radio expects a certain version of it; a new board can come with an older one,
// which shows as Wi-Fi trouble. Once per start, after the radio is online, this checks: if the
// C6 is older than this build expects, it downloads the matching firmware from Espressif (the
// server's certificate checked) and installs it, then restarts. Otherwise it does nothing.
// The C6 keeps its old firmware until the new one is fully written and checked.
#include <Arduino.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <esp32-hal-hosted.h>

#include "fw_update.h"
#include "c6_update.h"
#include "logbuf.h"

namespace c6update {

// 0 not checked yet, 1 running, 2 failed (tried again 10 min later), 3 done (up to date or updated)
static volatile uint8_t phase = 0;
static uint32_t failedAt = 0;

static void finish(bool ok) {
  if (!ok) failedAt = millis();
  phase = ok ? 3 : 2;
  vTaskDelete(nullptr);
}

static void task(void*) {
  uint32_t ma, mi, pa;
  hostedGetSlaveVersion(&ma, &mi, &pa);
  log_event("c6: co-processor firmware %u.%u.%u", (unsigned)ma, (unsigned)mi, (unsigned)pa);
  if (!hostedHasUpdate()) {
    log_event("c6: already up to date");
    return finish(true);
  }
  const char* url = hostedGetUpdateURL();
  log_event("c6: updating from %s", url);
  NetworkClientSecure tls;
  tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());  // the server's certificate is checked
  HTTPClient http;
  http.setTimeout(20000);
  bool ok = false;
  if (http.begin(tls, url)) {
    int code = http.GET();
    int len = http.getSize();
    if (code != 200 || len <= 0 || len > 4 * 1024 * 1024) {
      log_e("c6: download failed (HTTP %d, %d bytes)", code, len);
    } else if (!hostedBeginUpdate()) {
      log_e("c6: the co-processor won't take an update (its firmware may be too old for this)");
    } else {
      static uint8_t buf[2048];
      NetworkClient* s = http.getStreamPtr();
      int left = len, lastPct = -1;
      uint32_t idle = millis();
      bool failed = false;
      while (left > 0 && !failed && millis() - idle < 30000) {
        size_t n = s->available();
        if (!n) {
          delay(5);
          continue;
        }
        if (n > sizeof buf) n = sizeof buf;
        if ((int)n > left) n = left;
        int got = s->readBytes(buf, n);
        if (got <= 0) continue;
        idle = millis();
        if (!hostedWriteUpdate(buf, got)) failed = true;
        left -= got;
        int pct = (len - left) * 100 / len;
        if (pct / 10 != lastPct / 10) {
          log_event("c6: %d%%", pct);
          lastPct = pct;
        }
      }
      if (failed || left) log_e("c6: update stopped (%d bytes left); the old firmware stays", left);
      else if (!hostedEndUpdate()) log_e("c6: the co-processor didn't accept the new firmware; the old one stays");
      else {
        hostedActivateUpdate();  // can fail harmlessly on old firmware; the restart below switches over
        ok = true;
      }
    }
    http.end();
  }
  if (ok) {
    log_event("c6: updated: restarting");
    delay(1500);
    ESP.restart();
  }
  log_w("c6: will try again in 10 minutes");
  finish(false);
}

void startOnce() {
  if (phase == 1 || phase == 3) return;
  if (phase == 2 && millis() - failedAt < 10 * 60 * 1000UL) return;  // a dropped download: later
  phase = 1;
  if (xTaskCreatePinnedToCore(task, "c6update", 8192, nullptr, 1, nullptr, 0) != pdPASS) {
    failedAt = millis();
    phase = 2;
  }
}

}  // namespace c6update
