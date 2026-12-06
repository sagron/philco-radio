#pragma once
// Actions shared by the front panel and the app, so both behave identically.
#include <Arduino.h>

#include "app_state.h"

namespace cmd {

void setPower(bool on);
void setVolume(int v);
void resumeSource();  // play the current source again (after a weather alert's clips)
void setMute(bool m);
void selectSource(Source s);
void castStarted(const char* from, bool wake);  // see main.cpp followCasts
void castEnded();
void setCastWake(bool on, int offMin);
void setTreble(int v);
void setBass(int v);
void setSub(bool on);
// A sound profile; with pid, that profile's own version of it (overrides.h).
void selectProfile(int index, const String& pid = String());
// The tone now saved to the sound profile: the radio's, or with pid that profile's own version.
void saveProfile(const String& pid = String());
void startPairing();
void cancelPairing();
void trackSkip(int dir);
void playPause();  // pause/resume; live radio and a record can't pause, so those mute
void setSleep(int minutes);  // 0 cancels

// Speaker setup and room system (each sends its setting to the WiiM)
void setBalance(int b);          // -100..100
void setChannelMode(int m);      // 0 stereo, 1 left, 2 right, 3 mono
void setSubCrossover(int hz);
void setSubPhase(bool inverted);
void setSubDelay(int ms);
void setBassToMains(bool on);
void setRoomOutput(bool on);
void setFixedVolume(bool on);
void setTvInput(int which);  // 0 none, 1 optical, 2 HDMI ARC, 3 coaxial, 4 second line in
const char* tvMode();        // the streamer mode for it, or nullptr
void setHasPhono(bool on);   // a turntable is connected
void setHasSub(bool on);     // a subwoofer is connected
void applySpeakerSetup();        // send everything (at power-on and after a restore)

}  // namespace cmd
