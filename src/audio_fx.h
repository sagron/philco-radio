#pragma once
// Everything that changes the amp's volume goes through here, so effects can sit on top of
// the listening volume (state.volume) without changing it:
//   - static loudness following the dial (quieter as the pointer nears a station)
//   - a quick dip when tuning off a station, and a fade-in when a new one starts
//   - the alarm's slow volume ramp
#include <Arduino.h>

namespace fx {

void loop(uint32_t now);      // sends the resulting volume when it changes
void applyNow();              // the listening volume changed: send it promptly
void setStaticGain(float g);  // while static plays (1 = not static)
void muteForStart();          // a stream is about to start: hold it quiet...
void fadeIn(uint32_t ms);     // ...and bring it up once it plays
void dip();                   // the dial is leaving a station
void startRamp(uint32_t ms);  // alarm: from silence up to the listening volume
void cancelRamp();
int sentVolume();             // what the amp was last told
bool shaping();               // an effect is changing the volume (don't adopt the amp's)

}  // namespace fx
