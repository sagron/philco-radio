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
#include <mbedtls/sha256.h>

#include <cstring>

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
}

static void work() {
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
static void task(void*) {
  work();
  vTaskDelete(nullptr);  // the work's locals are gone by now: a task that deletes itself never runs its own destructors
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

// ---- Over the USB cable (pio run -e shantyman -t update_c6, tools/targets.py): no network
// needed, so it also works on a board whose old co-processor can't get onto the Wi-Fi.
//   laptop: C6UPDATE <bytes> <sha256 hex>      radio: C6> READY  (or C6> FAIL <why>)
//   laptop: up to 1024 bytes                   radio: C6> OK <bytes so far>   … until all sent
//   radio checks the SHA-256, then: C6> DONE (and restarts)  or  C6> FAIL <why>
// The replies are printed straight to the serial port, whatever the log level, one line each.
static constexpr size_t CHUNK = 1024;
static volatile bool serialBusy = false;
static size_t wantLen = 0;
static char wantSha[65] = "";

static void reply(const char* fmt, ...) {
  char line[96];
  va_list a;
  va_start(a, fmt);
  vsnprintf(line, sizeof line, fmt, a);
  va_end(a);
  Serial.printf("\nC6> %s\n", line);
  Serial.flush();
}

static void serialTask(void*) {
  static uint8_t buf[CHUNK];
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  bool ok = false;
  if (!hostedBeginUpdate()) reply("FAIL the co-processor won't take an update");
  else {
    while (Serial.available()) Serial.read();  // a repeated start line from the laptop isn't data
    reply("READY");
    size_t got = 0;
    Serial.setTimeout(10000);
    while (got < wantLen) {
      size_t n = std::min(CHUNK, wantLen - got);
      size_t r = Serial.readBytes(buf, n);
      if (r != n) {
        reply("FAIL nothing more arrived (%u of %u bytes)", (unsigned)got, (unsigned)wantLen);
        break;
      }
      mbedtls_sha256_update(&sha, buf, n);
      if (!hostedWriteUpdate(buf, n)) {
        reply("FAIL the co-processor didn't take part of it");
        break;
      }
      got += n;
      reply("OK %u", (unsigned)got);
    }
    if (got == wantLen) {
      uint8_t h[32];
      mbedtls_sha256_finish(&sha, h);
      char hex[65];
      for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", h[i]);
      if (strcasecmp(hex, wantSha) != 0) reply("FAIL checksum doesn't match: nothing changed");
      else if (!hostedEndUpdate()) reply("FAIL the co-processor didn't accept it: nothing changed");
      else {
        hostedActivateUpdate();  // can fail harmlessly on old firmware; the restart switches over
        ok = true;
      }
    }
  }
  mbedtls_sha256_free(&sha);
  if (ok) {
    reply("DONE");
    log_event("c6: updated over USB: restarting");
    delay(1000);
    ESP.restart();
  }
  serialBusy = false;
  vTaskDelete(nullptr);
}

void serialLoop() {
  static char line[100];
  static size_t len = 0;
  if (serialBusy) return;  // the transfer task reads the port
  while (Serial.available()) {
    int c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (len < sizeof line - 1) line[len++] = (char)c;
      else len = 0;  // not a command line: start again
      continue;
    }
    line[len] = 0;
    len = 0;
    unsigned long n = 0;
    char hex[65] = "";
    if (sscanf(line, "C6UPDATE %lu %64s", &n, hex) != 2) continue;
    if (n < 64 * 1024 || n > 4 * 1024 * 1024 || strlen(hex) != 64) {
      reply("FAIL that doesn't look like co-processor firmware");
      continue;
    }
    wantLen = n;
    strlcpy(wantSha, hex, sizeof wantSha);
    serialBusy = true;
    log_event("c6: update over USB (%lu bytes)", n);
    if (xTaskCreatePinnedToCore(serialTask, "c6usb", 8192, nullptr, 2, nullptr, 0) != pdPASS) {
      serialBusy = false;
      reply("FAIL out of memory");
    }
    return;
  }
}

}  // namespace c6update
