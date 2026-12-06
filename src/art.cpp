#include "art.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>

#include <mutex>

#include "config.h"

namespace art {
namespace {
constexpr size_t MAX_BYTES = 600 * 1024;  // big album covers are ~300 KB; anything past this is skipped
std::mutex lock;
String wanted;          // what's playing now wants this picture
String fallback;        // the original address, when it's https and the fetch failed
uint8_t* buf = nullptr;  // PSRAM
size_t len = 0;
String type;
uint32_t id = 0;  // changes with each new picture (the pages' cache key)

void clear() {
  if (buf) heap_caps_free(buf);
  buf = nullptr;
  len = 0;
  id = 0;
}

// Fetch into a fresh PSRAM buffer. Images only, up to MAX_BYTES, 5 s.
bool fetch(const String& url, uint8_t*& out, size_t& outLen, String& outType) {
  WiFiClient plain;
  WiFiClientSecure tls;
  tls.setInsecure();  // artwork only: shown, never trusted for anything
  HTTPClient http;
  http.setTimeout(5000);
  http.setConnectTimeout(3000);
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  const char* keep[] = {"Content-Type"};
  http.collectHeaders(keep, 1);
  bool ok = url.startsWith("https://") ? http.begin(tls, url) : http.begin(plain, url);
  if (!ok) return false;
  int code = http.GET();
  String ct = http.header("Content-Type");
  int size = http.getSize();  // -1 when chunked
  if (code != 200 || !ct.startsWith("image/") || size > (int)MAX_BYTES) {
    log_w("art: skipped %s (HTTP %d, %s, %d bytes)", url.c_str(), code, ct.c_str(), size);
    http.end();
    return false;
  }
  size_t cap = size > 0 ? (size_t)size : MAX_BYTES;
  uint8_t* b = (uint8_t*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
  if (!b) {
    http.end();
    return false;
  }
  WiFiClient* s = http.getStreamPtr();
  size_t got = 0;
  uint32_t t0 = millis();
  while (s && got < cap && millis() - t0 < 6000) {
    int avail = s->available();
    if (avail <= 0) {
      if (!s->connected() || (size > 0 && got >= (size_t)size)) break;
      delay(5);
      continue;
    }
    int n = s->read(b + got, std::min((size_t)avail, cap - got));
    if (n > 0) got += n;
  }
  http.end();
  if (got == 0 || (size > 0 && got < (size_t)size) || (size < 0 && got >= cap)) {  // cut short, or too big
    heap_caps_free(b);
    return false;
  }
  out = b;
  outLen = got;
  outType = ct.substring(0, 40);
  return true;
}
}  // namespace

void want(const String& url) {
  {
    std::lock_guard<std::mutex> g(lock);
    if (url == wanted) return;
    wanted = url;
    fallback = "";
    clear();
  }
  if (url.isEmpty() || !url.startsWith("http")) return;
  uint8_t* b = nullptr;
  size_t n = 0;
  String t;
  bool ok = fetch(url, b, n, t);
  std::lock_guard<std::mutex> g(lock);
  if (url != wanted) {  // something else started playing meanwhile
    if (b) heap_caps_free(b);
    return;
  }
  if (ok) {
    buf = b;
    len = n;
    type = t;
    id = esp_rom_crc32_le(n, b, n > 4096 ? 4096 : n) ^ (uint32_t)n;
    if (!id) id = 1;
  } else if (url.startsWith("https://")) {
    fallback = url;
  }
}

String pageUrl() {
  std::lock_guard<std::mutex> g(lock);
  if (id) return "/api/art?v=" + String(id, 16);
  return fallback;
}

bool copy(uint8_t*& data, size_t& n, String& t) {
  std::lock_guard<std::mutex> g(lock);
  if (!buf || !len) return false;
  data = (uint8_t*)heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
  if (!data) return false;
  memcpy(data, buf, len);
  n = len;
  t = type;
  return true;
}

}  // namespace art
