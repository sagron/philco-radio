#include "subnets.h"

#include <stdio.h>
#include <stdlib.h>

namespace shantyman {

static uint32_t maskOf(int prefix) { return prefix <= 0 ? 0 : 0xFFFFFFFFu << (32 - prefix); }

uint32_t Subnet::first() const { return prefix >= 31 ? net : net + 1; }
uint32_t Subnet::last() const {
  uint32_t bcast = net | ~maskOf(prefix);
  return prefix >= 31 ? bcast : bcast - 1;
}

bool parseIPv4(const std::string& s, uint32_t& out) {
  uint32_t v = 0;
  int parts = 0;
  size_t i = 0;
  while (parts < 4) {
    if (i >= s.size() || s[i] < '0' || s[i] > '9') return false;
    uint32_t n = 0;
    size_t digits = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
      n = n * 10 + (s[i++] - '0');
      if (++digits > 3 || n > 255) return false;
    }
    v = (v << 8) | n;
    if (++parts < 4) {
      if (i >= s.size() || s[i] != '.') return false;
      i++;
    }
  }
  if (i != s.size()) return false;
  out = v;
  return true;
}

std::string formatIPv4(uint32_t ip) {
  char b[16];
  snprintf(b, sizeof b, "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)(ip >> 16 & 255), (unsigned)(ip >> 8 & 255),
           (unsigned)(ip & 255));
  return b;
}

static std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

bool parseSubnets(const std::string& text, std::vector<Subnet>& out) {
  std::vector<Subnet> got;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find_first_of(",; \n", start);
    if (end == std::string::npos) end = text.size();
    std::string item = trim(text.substr(start, end - start));
    start = end + 1;
    if (item.empty()) continue;
    Subnet s;
    size_t slash = item.find('/');
    std::string addr = item.substr(0, slash);
    if (slash != std::string::npos) {
      std::string p = item.substr(slash + 1);
      if (p.empty() || p.size() > 2 || p.find_first_not_of("0123456789") != std::string::npos) return false;
      s.prefix = atoi(p.c_str());
      if (s.prefix > 32 || s.prefix < MIN_SWEEP_PREFIX) return false;
    }
    uint32_t ip;
    if (!parseIPv4(addr, ip)) return false;
    s.net = ip & maskOf(s.prefix);
    got.push_back(s);
  }
  out.insert(out.end(), got.begin(), got.end());
  return true;
}

Subnet ownSubnet(uint32_t ip, uint32_t mask) {
  int prefix = 0;
  while (prefix < 32 && (mask & (0x80000000u >> prefix))) prefix++;
  if (prefix < MIN_SWEEP_PREFIX) prefix = 24;
  Subnet s;
  s.prefix = prefix;
  s.net = ip & maskOf(prefix);
  return s;
}

}  // namespace shantyman
