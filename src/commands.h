#pragma once
// Actions shared by the front panel and the app, so both behave identically.
#include <Arduino.h>

#include "app_state.h"

namespace cmd {

void setPower(bool on);
void setVolume(int v);
void setMute(bool m);
void selectSource(Source s);
void setTreble(int v);
void setBass(int v);
void setSub(bool on);
void selectProfile(int index);
void saveProfile();
void startPairing();
void cancelPairing();
void trackSkip(int dir);
void setSleep(int minutes);  // 0 cancels

}  // namespace cmd
