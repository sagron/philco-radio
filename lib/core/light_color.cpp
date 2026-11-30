#include "light_color.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace shantyman {

bool rgbHexToRgbw(const std::string& hex, uint32_t& out) {
  std::string h = !hex.empty() && hex[0] == '#' ? hex.substr(1) : hex;
  if (h.size() != 6) return false;
  for (char c : h)
    if (!isxdigit((unsigned char)c)) return false;
  unsigned long v = strtoul(h.c_str(), nullptr, 16);
  int r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255;
  int w = r < g ? (r < b ? r : b) : (g < b ? g : b);
  out = (uint32_t)(r - w) << 24 | (uint32_t)(g - w) << 16 | (uint32_t)(b - w) << 8 | (uint32_t)w;
  return true;
}

std::string rgbwToHex(uint32_t c) {
  int w = c & 255;
  auto ch = [&](int shift) { int v = (int)(c >> shift & 255) + w; return v > 255 ? 255 : v; };
  char buf[8];
  snprintf(buf, sizeof buf, "#%02x%02x%02x", ch(24), ch(16), ch(8));
  return buf;
}

uint32_t kelvinToRgbw(int k) {
  if (k < 1800) k = 1800;
  if (k > 9000) k = 9000;
  int r = 0, b = 0, g = 0;
  if (k < 4000) {           // warm: red (and a little green) on top of white
    r = (4000 - k) * 110 / 2200;
    g = (4000 - k) * 25 / 2200;
  } else if (k > 4500) {    // cool: blue on top of white
    b = (k - 4500) * 90 / 4500;
  }
  return (uint32_t)r << 24 | (uint32_t)g << 16 | (uint32_t)b << 8 | 255u;
}

}  // namespace shantyman
