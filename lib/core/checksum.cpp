#include "checksum.h"

#include <cctype>

namespace shantyman {

static int nib(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  c = (char)std::tolower((unsigned char)c);
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

bool parseSha256(const std::string& text, uint8_t out[32]) {
  size_t i = 0;
  const size_t n = text.size();
  while (i < n) {
    while (i < n && nib(text[i]) < 0) i++;
    size_t j = i;
    while (j < n && nib(text[j]) >= 0) j++;
    if (j - i == 64) {
      for (int k = 0; k < 32; k++) out[k] = (uint8_t)(nib(text[i + 2 * k]) << 4 | nib(text[i + 2 * k + 1]));
      return true;
    }
    i = j;
  }
  return false;
}

std::string hex32(const uint8_t h[32]) {
  static const char* d = "0123456789abcdef";
  std::string s;
  for (int i = 0; i < 32; i++) {
    s += d[h[i] >> 4];
    s += d[h[i] & 15];
  }
  return s;
}

}  // namespace shantyman
