#include "acme_logic.h"

#include <cctype>
#include <cstring>

namespace shantyman {

std::string b64url(const uint8_t* d, size_t n) {
  static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string o;
  o.reserve((n + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < n; i += 3) {
    uint32_t v = (uint32_t)d[i] << 16 | (uint32_t)d[i + 1] << 8 | d[i + 2];
    o += A[v >> 18 & 63]; o += A[v >> 12 & 63]; o += A[v >> 6 & 63]; o += A[v & 63];
  }
  if (n - i == 1) {
    uint32_t v = (uint32_t)d[i] << 16;
    o += A[v >> 18 & 63]; o += A[v >> 12 & 63];
  } else if (n - i == 2) {
    uint32_t v = (uint32_t)d[i] << 16 | (uint32_t)d[i + 1] << 8;
    o += A[v >> 18 & 63]; o += A[v >> 12 & 63]; o += A[v >> 6 & 63];
  }
  return o;  // no padding (RFC 7515)
}

// ---- SHA-256 (FIPS 180-4), small and portable
static inline uint32_t ror(uint32_t x, int n) { return x >> n | x << (32 - n); }
void sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
  static const uint32_t K[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
      0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
      0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
      0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
      0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
      0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  uint64_t bits = (uint64_t)len * 8;
  size_t total = ((len + 9 + 63) / 64) * 64;
  uint8_t blk[64];
  for (size_t off = 0; off < total; off += 64) {
    for (size_t j = 0; j < 64; j++) {
      size_t p = off + j;
      uint8_t b;
      if (p < len) b = data[p];
      else if (p == len) b = 0x80;
      else if (p >= total - 8) b = (uint8_t)(bits >> (8 * (total - 1 - p)));
      else b = 0;
      blk[j] = b;
    }
    uint32_t w[64];
    for (int t = 0; t < 16; t++) w[t] = (uint32_t)blk[4 * t] << 24 | (uint32_t)blk[4 * t + 1] << 16 | (uint32_t)blk[4 * t + 2] << 8 | blk[4 * t + 3];
    for (int t = 16; t < 64; t++) {
      uint32_t s0 = ror(w[t - 15], 7) ^ ror(w[t - 15], 18) ^ (w[t - 15] >> 3);
      uint32_t s1 = ror(w[t - 2], 17) ^ ror(w[t - 2], 19) ^ (w[t - 2] >> 10);
      w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int t = 0; t < 64; t++) {
      uint32_t t1 = k + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[t] + w[t];
      uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
  }
  for (int i = 0; i < 8; i++) {
    out[4 * i] = h[i] >> 24; out[4 * i + 1] = h[i] >> 16; out[4 * i + 2] = h[i] >> 8; out[4 * i + 3] = h[i];
  }
}

std::string sha256Raw(const std::string& s) {
  uint8_t o[32];
  sha256((const uint8_t*)s.data(), s.size(), o);
  return std::string((const char*)o, 32);
}

std::string ecJwk(const uint8_t x[32], const uint8_t y[32]) {
  return std::string("{\"crv\":\"P-256\",\"kty\":\"EC\",\"x\":\"") + b64url(x, 32) + "\",\"y\":\"" + b64url(y, 32) + "\"}";
}

std::string jwkThumbprint(const uint8_t x[32], const uint8_t y[32]) { return b64url(sha256Raw(ecJwk(x, y))); }

static bool derLen(const uint8_t* d, size_t n, size_t& i, size_t& len) {
  if (i >= n) return false;
  uint8_t b = d[i++];
  if (b < 0x80) { len = b; return true; }
  int k = b & 0x7f;
  if (k < 1 || k > 2 || i + k > n) return false;
  len = 0;
  while (k--) len = len << 8 | d[i++];
  return true;
}

bool derSigToRaw(const uint8_t* d, size_t n, uint8_t out[64]) {
  size_t i = 0, len;
  if (n < 8 || d[i++] != 0x30 || !derLen(d, n, i, len) || i + len != n) return false;
  for (int part = 0; part < 2; part++) {
    if (i >= n || d[i++] != 0x02 || !derLen(d, n, i, len) || i + len > n || len == 0) return false;
    const uint8_t* v = d + i;
    size_t l = len;
    while (l > 0 && *v == 0) { v++; l--; }  // drop sign padding
    if (l > 32) return false;
    memset(out + part * 32, 0, 32 - l);
    memcpy(out + part * 32 + (32 - l), v, l);
    i += len;
  }
  return i == n;
}

std::string dns01Value(const std::string& token, const std::string& thumb) { return b64url(sha256Raw(token + "." + thumb)); }

std::string challengeName(const std::string& domain) { return "_acme-challenge." + domain; }

std::vector<std::string> zoneCandidates(const std::string& name) {
  std::vector<std::string> out;
  std::string n = name;
  while (!n.empty() && n.back() == '.') n.pop_back();
  size_t p = 0;
  for (;;) {
    std::string rest = n.substr(p);
    if (rest.find('.') == std::string::npos) break;  // stop before a bare TLD
    out.push_back(rest);
    size_t dot = n.find('.', p);
    if (dot == std::string::npos) break;
    p = dot + 1;
  }
  return out;
}

bool validCertDomain(const std::string& d) {
  if (d.size() < 3 || d.size() > 253 || d.front() == '.' || d.back() == '.' || d.front() == '-') return false;
  int labels = 1;
  size_t lab = 0;
  for (size_t i = 0; i < d.size(); i++) {
    char c = d[i];
    if (c == '.') {
      if (lab == 0 || d[i - 1] == '-') return false;
      labels++; lab = 0; continue;
    }
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    if (!ok || ++lab > 63) return false;
  }
  if (labels < 2) return false;
  std::string tail = d.size() >= 6 ? d.substr(d.size() - 6) : "";
  for (auto& c : tail) c = (char)tolower((unsigned char)c);
  return tail != ".local";
}

bool renewDue(bool haveCertForDomain, int daysLeft) { return !haveCertForDomain || daysLeft <= 30; }

uint32_t retryHours(int failures) { return failures <= 1 ? 1 : failures == 2 ? 4 : 24; }

}  // namespace shantyman
