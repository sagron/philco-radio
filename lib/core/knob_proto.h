#pragma once
// I2C messages between the main ESP32 (master) and each haptic knob controller (slave,
// addresses KNOB_ADDR_BASE + 0..3, set by two strap pins on the knob board).
//
// Master writes one command per transaction; master reads a fixed 8-byte status.
#include <stddef.h>
#include <stdint.h>

#include "haptic.h"

namespace shantyman {

constexpr uint8_t KNOB_ADDR_BASE = 0x30;
constexpr uint8_t KNOB_PROTO_VERSION = 1;

enum KnobCmd : uint8_t {
  KNOB_CONFIG = 1,  // + HapticConfig (10 bytes)
  KNOB_MOVE = 2,    // + int16 position
  KNOB_ZERO = 3,    // arrow points at minPos now (saved on the knob)
  KNOB_MOTOR = 4,   // + uint8 on/off (off = free spinning, still reports turns)
};

struct KnobStatus {
  int16_t position = 0;
  uint8_t pushes = 0;     // rolling count of presses (so a quick tap between reads isn't lost)
  bool pressed = false;   // push switch held now
  bool moving = false;
  bool motorOn = false;
  bool sensorOk = false;
};

constexpr size_t KNOB_CONFIG_LEN = 1 + 10;
constexpr size_t KNOB_STATUS_LEN = 8;

size_t encodeConfig(const HapticConfig& c, uint8_t* out);           // returns KNOB_CONFIG_LEN
bool decodeConfig(const uint8_t* in, size_t len, HapticConfig& c);  // in excludes nothing: in[0] == KNOB_CONFIG
size_t encodeMove(int16_t pos, uint8_t* out);                       // 3 bytes
void encodeStatus(const KnobStatus& s, uint8_t* out);               // KNOB_STATUS_LEN bytes
bool decodeStatus(const uint8_t* in, size_t len, KnobStatus& s);    // checks magic + version

// Detents moved since the last read, from two positions (int16 wrap-safe).
inline int positionDelta(int16_t now, int16_t before) { return (int16_t)(now - before); }

}  // namespace shantyman
