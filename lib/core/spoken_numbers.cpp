#include "spoken_numbers.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>

namespace shantyman {

// The words of a frequency, then each gets its place.
static void secondPair(std::vector<std::string>& w, int r) {  // "forty" (1440), "oh five" (1005), "hundred" (1500)
  if (r == 0) {
    w.push_back("hundred");
  } else if (r < 10) {
    w.push_back("oh");
    w.push_back(std::to_string(r));
  } else {
    w.push_back(std::to_string(r));
  }
}

std::vector<std::string> spokenFrequency(Band band, uint32_t khz) {
  std::vector<std::string> w;
  const char* tag = "tag-fm";
  khz = clampToBand(band, khz);
  switch (band) {
    case Band::FM: {  // MHz, then a tenth unless it's .0
      int tenths = (int)((khz + 50) / 100), mhz = tenths / 10, frac = tenths % 10;
      if (mhz < 100) {
        w.push_back(std::to_string(mhz));  // "ninety-eight"
      } else if (mhz == 100) {
        w.push_back("1");  // "one hundred"
        w.push_back("hundred");
      } else {
        w.push_back("1");  // "one oh seven"
        secondPair(w, mhz - 100);
      }
      if (frac) {
        w.push_back("point");
        w.push_back(std::to_string(frac));
      }
      break;
    }
    case Band::AM: {  // kHz, in pairs
      tag = "tag-am";
      int k = (int)khz;
      if (k == 1000) {
        w.push_back("1");  // "one thousand"
        w.push_back("thousand");
      } else {
        w.push_back(std::to_string(k / 100));  // "fourteen", or "eight" for 880
        secondPair(w, k % 100);
      }
      break;
    }
    case Band::SW: {  // MHz, then the kHz as digits without trailing zeros
      tag = "tag-mhz";
      int mhz = (int)(khz / 1000), rest = (int)(khz % 1000);
      w.push_back(std::to_string(mhz));
      if (rest) {
        char d[4];
        snprintf(d, sizeof d, "%03d", rest);
        int len = 3;
        while (len > 0 && d[len - 1] == '0') len--;
        w.push_back("point");
        for (int i = 0; i < len; i++) w.push_back(d[i] == '0' ? std::string("oh") : std::string(1, d[i]));
      }
      break;
    }
  }
  std::vector<std::string> out;
  for (size_t i = 0; i < w.size(); i++)
    out.push_back((i + 1 == w.size() ? "last-" : i == 0 ? "first-" : "mid-") + w[i]);
  out.push_back(tag);
  return out;
}

std::vector<std::string> frequencyUnits() {
  std::vector<std::string> all;
  for (int b = 0; b < BAND_COUNT; b++) {
    const BandInfo& i = BANDS[b];
    for (uint32_t k = i.minKhz; k <= i.maxKhz; k += i.stepKhz)
      for (auto& u : spokenFrequency(static_cast<Band>(b), k)) all.push_back(u);
  }
  std::sort(all.begin(), all.end());
  all.erase(std::unique(all.begin(), all.end()), all.end());
  return all;
}

std::vector<std::vector<std::string>> unitStandIns(const std::string& unit) {
  size_t dash = unit.find('-');
  if (dash == std::string::npos || unit.compare(0, dash, "tag") == 0) return {};
  const std::string place = unit.substr(0, dash), word = unit.substr(dash + 1);
  static const char* const ORDER[][3] = {{"first", "mid", "last"}, {"mid", "last", "first"}, {"last", "mid", "first"}};
  const char* const* order = place == "first" ? ORDER[0] : place == "mid" ? ORDER[1] : ORDER[2];
  std::vector<std::vector<std::string>> out;
  for (int i = 1; i < 3; i++) out.push_back({std::string(order[i]) + "-" + word});
  if (word.size() == 2 && word[0] >= '2' && word[0] <= '9' && word[1] >= '1' && word[1] <= '9') {
    // "ninety" then "eight": the tens leads (first, or mid inside a reading), the digit follows.
    const std::string tensPlace = place == "last" ? "first" : place, digitPlace = place == "first" ? "mid" : place;
    out.push_back({tensPlace + "-" + word.substr(0, 1) + "0", digitPlace + "-" + word.substr(1)});
  }
  return out;
}

std::string frequencyClipId(Band band, uint32_t khz) {
  std::string name = bandInfo(band).name;
  for (char& c : name) c = (char)(c - 'A' + 'a');
  return "f-" + name + "-" + std::to_string(khz);
}

bool parseFrequencyClipId(const char* id, Band& band, uint32_t& khz) {
  if (!id || strncmp(id, "f-", 2) != 0 || strlen(id) < 6 || id[4] != '-') return false;
  if (id[2] < 'a' || id[2] > 'z' || id[3] < 'a' || id[3] > 'z') return false;
  char name[3] = {(char)(id[2] - 'a' + 'A'), (char)(id[3] - 'a' + 'A'), 0};
  if (!bandFromName(name, band)) return false;
  const char* d = id + 5;
  size_t n = strlen(d);
  if (n < 1 || n > 6 || d[0] == '0') return false;
  uint32_t k = 0;
  for (size_t i = 0; i < n; i++) {
    if (d[i] < '0' || d[i] > '9') return false;
    k = k * 10 + (uint32_t)(d[i] - '0');
  }
  const BandInfo& i = bandInfo(band);
  if (k < i.minKhz || k > i.maxKhz) return false;
  khz = k;
  return true;
}

static uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

bool wavSamples(const uint8_t* p, size_t n, size_t& start, size_t& len, WavFormat& f) {
  if (n < 12 || memcmp(p, "RIFF", 4) != 0 || memcmp(p + 8, "WAVE", 4) != 0) return false;
  bool haveFmt = false;
  for (size_t at = 12; at + 8 <= n;) {
    const uint32_t size = le32(p + at + 4);
    const size_t body = at + 8;
    if (!memcmp(p + at, "fmt ", 4) && size >= 16 && body + 16 <= n) {
      if (le16(p + body) != 1) return false;  // PCM only
      f.channels = le16(p + body + 2);
      f.rate = le32(p + body + 4);
      f.bits = le16(p + body + 14);
      haveFmt = true;
    } else if (!memcmp(p + at, "data", 4)) {
      if (!haveFmt) return false;
      start = body;
      len = std::min<size_t>(size, n - body);
      return true;
    }
    if (size > n - body) return false;
    at = body + size + (size & 1);  // chunks are padded to even sizes
  }
  return false;
}

void wavHeader(uint8_t out[44], uint32_t rate, uint32_t dataBytes) {
  memcpy(out, "RIFF", 4);
  put32(out + 4, 36 + dataBytes);
  memcpy(out + 8, "WAVEfmt ", 8);
  put32(out + 16, 16);
  out[20] = 1, out[21] = 0;  // PCM
  out[22] = 1, out[23] = 0;  // mono
  put32(out + 24, rate);
  put32(out + 28, rate * 2);
  out[32] = 2, out[33] = 0;   // bytes per frame
  out[34] = 16, out[35] = 0;  // bits
  memcpy(out + 36, "data", 4);
  put32(out + 40, dataBytes);
}

}  // namespace shantyman
