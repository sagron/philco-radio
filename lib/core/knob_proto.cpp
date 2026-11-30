#include "knob_proto.h"

#include <math.h>

namespace shantyman {

static void put16(uint8_t* p, int v) {
  p[0] = (uint8_t)(v & 0xFF);
  p[1] = (uint8_t)((v >> 8) & 0xFF);
}
static int16_t get16(const uint8_t* p) { return (int16_t)(p[0] | (p[1] << 8)); }
static uint8_t unit(float v) { return (uint8_t)lroundf((v < 0 ? 0 : v > 1 ? 1 : v) * 255); }

size_t encodeConfig(const HapticConfig& c, uint8_t* out) {
  out[0] = KNOB_CONFIG;
  put16(out + 1, c.minPos);
  put16(out + 3, c.maxPos);
  put16(out + 5, (int)lroundf(c.width * 10000));  // 0.0001 rad
  out[7] = unit(c.detent);
  out[8] = unit(c.endStop);
  out[9] = (c.bounded ? 1 : 0) | (c.offClick ? 2 : 0);
  out[10] = 0;
  return KNOB_CONFIG_LEN;
}

bool decodeConfig(const uint8_t* in, size_t len, HapticConfig& c) {
  if (len < KNOB_CONFIG_LEN || in[0] != KNOB_CONFIG) return false;
  HapticConfig x;
  x.minPos = get16(in + 1);
  x.maxPos = get16(in + 3);
  int w = (uint16_t)get16(in + 5);
  if (w < 100 || x.maxPos < x.minPos) return false;  // under 0.01 rad per click: nonsense
  x.width = w / 10000.0f;
  x.detent = in[7] / 255.0f;
  x.endStop = in[8] / 255.0f;
  x.bounded = in[9] & 1;
  x.offClick = in[9] & 2;
  c = x;
  return true;
}

size_t encodeMove(int16_t pos, uint8_t* out) {
  out[0] = KNOB_MOVE;
  put16(out + 1, pos);
  return 3;
}

void encodeStatus(const KnobStatus& s, uint8_t* out) {
  out[0] = 'K';
  out[1] = KNOB_PROTO_VERSION;
  put16(out + 2, s.position);
  out[4] = s.pushes;
  out[5] = (s.pressed ? 1 : 0) | (s.moving ? 2 : 0) | (s.motorOn ? 4 : 0) | (s.sensorOk ? 8 : 0);
  out[6] = out[7] = 0;
}

bool decodeStatus(const uint8_t* in, size_t len, KnobStatus& s) {
  if (len < KNOB_STATUS_LEN || in[0] != 'K' || in[1] != KNOB_PROTO_VERSION) return false;
  s.position = get16(in + 2);
  s.pushes = in[4];
  s.pressed = in[5] & 1;
  s.moving = in[5] & 2;
  s.motorOn = in[5] & 4;
  s.sensorOk = in[5] & 8;
  return true;
}

}  // namespace shantyman
