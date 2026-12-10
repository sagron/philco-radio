#include "ir_decode.h"

#include <stdio.h>

namespace shantyman {

static bool near(uint32_t v, uint32_t want, uint32_t pct = 30) {
  uint32_t d = want * pct / 100;
  return v + d >= want && v <= want + d;
}

static std::string hex(char tag, uint32_t v, int digits) {
  char b[16];
  snprintf(b, sizeof b, "%c%0*X", tag, digits, (unsigned)v);
  return b;
}

// Pulse-distance, 32 bits LSB first, after a header (NEC: 9000/4500, Samsung: 4500/4500): each
// bit is a ~560 mark, then a ~560 (0) or ~1690 (1) space.
static bool distance32(const uint16_t* us, size_t n, uint32_t& out) {
  if (n < 2 + 64 + 1) return false;
  uint32_t v = 0;
  for (int b = 0; b < 32; b++) {
    uint16_t mark = us[2 + b * 2], space = us[3 + b * 2];
    if (!near(mark, 560, 50)) return false;
    if (near(space, 1690, 35)) v |= 1u << b;
    else if (!near(space, 560, 50)) return false;
  }
  out = v;
  return true;
}

// Sony SIRC: 2400 header mark, then for each bit a 600 space and a 600 (0) or 1200 (1) mark,
// LSB first; 12, 15 or 20 bits.
static bool sony(const uint16_t* us, size_t n, IrResult& r) {
  if (!near(us[0], 2400, 25)) return false;
  int bits = 0;
  uint32_t v = 0;
  for (size_t i = 1; i + 1 < n && bits < 20; i += 2) {
    if (!near(us[i], 600, 50)) return false;
    uint16_t m = us[i + 1];
    if (near(m, 1200, 30)) v |= 1u << bits;
    else if (!near(m, 600, 50)) return false;
    bits++;
  }
  if (bits != 12 && bits != 15 && bits != 20) return false;
  char b[16];
  snprintf(b, sizeof b, "Y%02X%05X", bits, (unsigned)v);
  r.code = b;
  return true;
}

// Philips RC5: Manchester code, 889 µs half-bits, 14 bits (two start bits, toggle, 5 address,
// 6 command). The receiver's first mark is the second half of the first start bit.
static bool rc5(const uint16_t* us, size_t n, IrResult& r) {
  uint8_t half[64];
  int h = 0;
  half[h++] = 0;  // the first start bit's space half, before the first edge
  for (size_t i = 0; i < n; i++) {
    int k = near(us[i], 889, 35) ? 1 : near(us[i], 1778, 30) ? 2 : 0;
    if (!k || h + k > 64) return false;
    uint8_t level = (i % 2 == 0) ? 1 : 0;  // marks at even indexes
    for (int j = 0; j < k; j++) half[h++] = level;
  }
  if (h % 2) half[h++] = 0;  // the last bit's trailing space half isn't seen as an edge
  if (h != 28) return false;
  uint32_t v = 0;
  for (int b = 0; b < 14; b++) {
    uint8_t a = half[b * 2], c = half[b * 2 + 1];
    if (a == c) return false;
    v = v << 1 | (c ? 1 : 0);  // space then mark: a 1
  }
  if (!(v >> 13 & 1)) return false;  // first start bit is always 1
  v &= ~(1u << 11);                   // drop the toggle bit, so every press reads the same
  r.code = hex('R', v, 4);
  return true;
}

// Anything else: the pattern of short and long pulses, in units of the shortest one, hashed.
static bool hashed(const uint16_t* us, size_t n, IrResult& r) {
  if (n < 12) return false;  // too short to be a real button
  uint16_t unit = 0xFFFF;
  for (size_t i = 0; i < n; i++) if (us[i] >= 150 && us[i] < unit) unit = us[i];
  if (unit == 0xFFFF) return false;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) {
    uint32_t q = (us[i] + unit / 2) / unit;
    if (q > 8) q = 8;
    h = (h ^ q) * 16777619u;
  }
  r.code = hex('H', h, 8);
  return true;
}

IrResult irDecode(const uint16_t* us, size_t n) {
  IrResult r;
  if (!us || n < 3) return r;
  uint32_t v;
  if (near(us[0], 9000, 20)) {
    if (near(us[1], 2250, 25) && near(us[2], 560, 50)) { r.repeat = true; return r; }
    if (near(us[1], 4500, 20) && distance32(us, n, v)) { r.code = hex('N', v, 8); return r; }
  }
  if (near(us[0], 4500, 20) && near(us[1], 4500, 20) && distance32(us, n, v)) { r.code = hex('S', v, 8); return r; }
  if (sony(us, n, r) || rc5(us, n, r) || hashed(us, n, r)) return r;
  return r;
}

bool irCodeValid(const std::string& c) {
  if (c.size() < 2 || c.size() > 15) return false;
  if (c[0] != 'N' && c[0] != 'S' && c[0] != 'Y' && c[0] != 'R' && c[0] != 'H') return false;
  for (size_t i = 1; i < c.size(); i++)
    if (!((c[i] >= '0' && c[i] <= '9') || (c[i] >= 'A' && c[i] <= 'F'))) return false;
  return true;
}

IrPresses::Kind IrPresses::feed(const IrResult& r, uint32_t now, bool steps, uint32_t delayMs, uint32_t repeatMs,
                                uint32_t gapMs, uint32_t holdMsIn) {
  bool held = !last.empty() && now - lastSeen <= gapMs;
  if (r.repeat) {  // NEC: the last button is still down
    if (!held) return Nothing;
    lastSeen = now;
  } else if (r.code.empty()) {
    return Nothing;
  } else if (held && r.code == last) {  // the whole frame again: still held
    lastSeen = now;
  } else {  // a new press
    last = r.code;
    lastSeen = pressedAt = firedAt = now;
    holdMs = holdMsIn;
    pendingTap = holdMs > 0;
    return holdMs ? Nothing : Press;
  }
  if (holdMs) {  // a hold-able button: only its hold, once
    if (pendingTap && now - pressedAt >= holdMs) {
      pendingTap = false;
      return Hold;
    }
    return Nothing;
  }
  if (steps && now - pressedAt >= delayMs && now - firedAt >= repeatMs) {
    firedAt = now;
    return Repeat;
  }
  return Nothing;
}

IrPresses::Kind IrPresses::tick(uint32_t now, uint32_t gapMs) {
  if (!pendingTap || now - lastSeen <= gapMs) return Nothing;
  pendingTap = false;
  return Tap;
}

}  // namespace shantyman
