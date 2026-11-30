#include "power_seq.h"

namespace shantyman {

void PowerSequencer::requestOn(uint32_t now) {
  if (state_ == PowerState::On || state_ == PowerState::Starting) return;
  // From WaitingForTurntable the outlet is still on, so the Fosi is already settled.
  state_ = (state_ == PowerState::WaitingForTurntable) ? PowerState::On : PowerState::Starting;
  since_ = now;
}

void PowerSequencer::requestOff(uint32_t now) {
  if (state_ == PowerState::Off || state_ == PowerState::WaitingForTurntable) return;
  state_ = PowerState::WaitingForTurntable;
  since_ = now;
}

PowerOutputs PowerSequencer::update(uint32_t now, bool turntableRunning, bool subWanted) {
  PowerOutputs o;
  switch (state_) {
    case PowerState::Off:
      break;
    case PowerState::Starting:
      o.outlet = true;
      if ((uint32_t)(now - since_) >= settleMs_) {
        state_ = PowerState::On;
        o.subRelay = subWanted;
        o.audioOn = true;
      }
      break;
    case PowerState::On:
      o.outlet = true;
      o.subRelay = subWanted;
      o.audioOn = true;
      break;
    case PowerState::WaitingForTurntable:
      // Audio and sub are already off; keep the outlet on until the platter stops.
      if (!turntableRunning || (uint32_t)(now - since_) >= ttTimeoutMs_) {
        state_ = PowerState::Off;
      } else {
        o.outlet = true;
      }
      break;
  }
  return o;
}

}  // namespace shantyman
