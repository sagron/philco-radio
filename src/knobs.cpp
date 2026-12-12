#include "knobs.h"

#include <Wire.h>

#include "app_state.h"
#include "knob_map.h"
#include "knob_proto.h"
#include "panel.h"

using namespace shantyman;

namespace knobs {

static bool found[KNOB_COUNT];
static KnobStatus st[KNOB_COUNT];
static int16_t lastPos[KNOB_COUNT];
static uint8_t lastPushes[KNOB_COUNT];
static uint32_t forcePressUntil[KNOB_COUNT];
static uint32_t lastTurnAt[KNOB_COUNT];
static uint8_t sentConfig[KNOB_COUNT][KNOB_CONFIG_LEN];
static bool haveTarget[KNOB_COUNT];
static int16_t lastTarget[KNOB_COUNT];
static uint32_t lastRead = 0, lastSync = 0;
static bool held = false;          // a power cut: the controllers are unpowered
static bool configSent[KNOB_COUNT];

static uint8_t addr(int i) { return KNOB_ADDR_BASE + i; }

static bool send(int i, const uint8_t* buf, size_t len) {
  Wire.beginTransmission(addr(i));
  Wire.write(buf, len);
  return Wire.endTransmission() == 0;
}

static bool read(int i, KnobStatus& out) {
  uint8_t buf[KNOB_STATUS_LEN];
  if (Wire.requestFrom(addr(i), (uint8_t)KNOB_STATUS_LEN) != KNOB_STATUS_LEN) return false;
  for (size_t k = 0; k < KNOB_STATUS_LEN; k++) buf[k] = Wire.read();
  return decodeStatus(buf, sizeof buf, out);
}

void begin() {
  for (int i = 0; i < KNOB_COUNT; i++) {
    KnobStatus s;
    found[i] = read(i, s);
    if (found[i]) {
      st[i] = s;
      lastPos[i] = s.position;
      lastPushes[i] = s.pushes;
      log_i("Haptic knob %d at 0x%02X%s", i, addr(i), s.sensorOk ? "" : " (sensor not ready)");
    }
  }
}

bool present(int i) { return i >= 0 && i < KNOB_COUNT && found[i]; }
int16_t position(int i) { return present(i) ? st[i].position : 0; }

void poll(uint32_t now, int delta[KNOB_COUNT], bool pressed[KNOB_COUNT]) {
  if (held) {
    for (int i = 0; i < KNOB_COUNT; i++) delta[i] = 0, pressed[i] = false;
    return;
  }
  if (now - lastRead >= 10) {
    lastRead = now;
    for (int i = 0; i < KNOB_COUNT; i++) {
      if (!found[i]) continue;
      KnobStatus s;
      if (!read(i, s)) continue;
      st[i] = s;
    }
  }
  for (int i = 0; i < KNOB_COUNT; i++) {
    delta[i] = 0;
    pressed[i] = false;
    if (!found[i]) continue;
    // Turns the knob made itself (moving to a position) aren't the user's.
    int d = positionDelta(st[i].position, lastPos[i]);
    lastPos[i] = st[i].position;
    if (d && !st[i].moving) {
      delta[i] = d;
      lastTurnAt[i] = now;
    }
    // A press that came and went between two reads still counts as one.
    if (st[i].pushes != lastPushes[i]) {
      lastPushes[i] = st[i].pushes;
      if (!st[i].pressed) forcePressUntil[i] = now + 60;
    }
    pressed[i] = st[i].pressed || (int32_t)(forcePressUntil[i] - now) > 0;
  }
}

void loop(uint32_t now) {
  if (held || now - lastSync < 30) return;
  lastSync = now;
  const ControlMap& cm = panel::map();
  KnobValues v;
  v.power = state.power;
  v.volume = state.volume;
  v.treble = state.treble;
  v.bass = state.bass;
  v.band = state.band;
  v.onRadio = state.source == Source::Radio;
  v.khz = state.currentKhz();
  for (int i = 0; i < KNOB_COUNT; i++) {
    if (!found[i]) continue;
    const KnobConfig& kc = cm.knob[i];
    // Feel: resend when the knob's job (or the band, for tuning) changes.
    uint8_t cfg[KNOB_CONFIG_LEN];
    encodeConfig(hapticFor(kc.turn, kc.offAtMin, kc.feel, state.band), cfg);
    if ((!configSent[i] || memcmp(cfg, sentConfig[i], sizeof cfg) != 0) && send(i, cfg, sizeof cfg)) {
      memcpy(sentConfig[i], cfg, sizeof cfg);
      configSent[i] = true;
      haveTarget[i] = false;  // re-point the arrow under the new layout
    }
    // Arrow: follow the value, but never fight a hand that's turning the knob.
    int16_t target;
    if (!positionFor(kc.turn, kc.offAtMin, v, target)) continue;
    if (haveTarget[i] && target == lastTarget[i]) continue;
    if (now - lastTurnAt[i] < 600) continue;
    int off = abs(positionDelta(target, st[i].position));
    // Tuning: small differences are the dial snapping onto a station; leave the knob be.
    bool needed = kc.turn == KnobTurn::Tune ? off > 2 : off > 0;
    uint8_t mv[3];
    encodeMove(target, mv);
    if (!needed || send(i, mv, sizeof mv)) {
      haveTarget[i] = true;
      lastTarget[i] = target;
    }
  }
}

void zero(int i) {
  if (!present(i)) return;
  uint8_t b = KNOB_ZERO;
  send(i, &b, 1);
  haveTarget[i] = false;  // then point it at the current value
}

void suspend(bool on) {
  if (on == held) return;
  held = on;
  if (on) return;
  // The power's back and the controllers have restarted: find them again, take where each knob is
  // now as the starting point (no phantom turns or presses), and send each its feel again.
  for (int i = 0; i < KNOB_COUNT; i++) {
    KnobStatus s;
    found[i] = read(i, s);
    if (found[i]) {
      st[i] = s;
      lastPos[i] = s.position;
      lastPushes[i] = s.pushes;
    }
    configSent[i] = false;
    haveTarget[i] = false;
  }
}

void addStatus(JsonArray a) {
  for (int i = 0; i < KNOB_COUNT; i++) {
    JsonObject o = a.add<JsonObject>();
    o["h"] = found[i];
    if (found[i]) {
      o["pos"] = st[i].position;
      o["ok"] = st[i].sensorOk;
    }
  }
}

}  // namespace knobs
