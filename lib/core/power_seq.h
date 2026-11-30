#pragma once
// Power sequencing for the switched outlets (Fosi + turntable share the IoT relay trigger)
// and the sub speaker relay, so the sub never thumps.
//
//   On:  outlet on -> wait FOSI settle -> sub relay closed -> audio unmuted
//   Off: audio muted + sub relay open -> outlet off, but only once the turntable platter
//        has stopped (so the arm can return), or after a timeout.
#include <stdint.h>

namespace shantyman {

struct PowerOutputs {
  bool outlet = false;    // IoT relay trigger
  bool subRelay = false;  // sub speaker connected
  bool audioOn = false;   // WiiM unmuted
};

enum class PowerState : uint8_t { Off, Starting, On, WaitingForTurntable };

class PowerSequencer {
 public:
  PowerSequencer(uint32_t settleMs, uint32_t turntableTimeoutMs)
      : settleMs_(settleMs), ttTimeoutMs_(turntableTimeoutMs) {}

  void requestOn(uint32_t now);
  void requestOff(uint32_t now);
  // Call often. subWanted = current profile wants the sub on.
  PowerOutputs update(uint32_t now, bool turntableRunning, bool subWanted);

  PowerState state() const { return state_; }
  bool isOn() const { return state_ == PowerState::Starting || state_ == PowerState::On; }

 private:
  uint32_t settleMs_, ttTimeoutMs_;
  PowerState state_ = PowerState::Off;
  uint32_t since_ = 0;
};

}  // namespace shantyman
