#pragma once
// Dial pointer: stepper on the original dial cord. Homes to the left end at startup and
// before power-off, then moves to the frequency the state says is playing.
#include <Arduino.h>

#include "bands.h"
#include "dial_map.h"

namespace dial {

void begin();                      // starts the stepper task; homes on first call to home()
void home();                       // re-home (async)
bool homed();
void moveToKhz(shantyman::Band band, uint32_t khz);
void park();                       // move to home position (used at power-off)
void jog(long steps);              // calibration: nudge the pointer
void moveToStep(long steps);       // self-test: absolute position (0..DIAL_TRAVEL_STEPS)
long position();                   // current step position
void addCalPoint(shantyman::Band band, uint32_t khz);  // record current position as khz
void clearCal(shantyman::Band band);  // back to defaults for one band
bool moving();
// A power cut: the motor's supply is gone. Hold still with STEP, DIR and EN low (no current into
// the unpowered driver); when it's over, home again, as steps may have been lost (src/outage.cpp).
void suspend(bool on);
shantyman::DialMap& map();
void loadCalibration();            // from /calibration.json if present
bool saveCalibration();

}  // namespace dial
