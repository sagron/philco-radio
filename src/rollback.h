#pragma once
// Going back by itself after a bad update. A new firmware runs "on trial": if it crashes or
// hangs before it has been online for a minute, three times in a row, the radio switches back to
// the version it had before and says so in the app. Works on both boards (no special bootloader).
#include <Arduino.h>

namespace rollback {

void begin();                              // very early in setup(): counts the start, may switch back
void markPending(const String& version);   // just before restarting into a freshly written firmware
void loop(uint32_t now, bool online);      // online for 60 s → the new version is kept
String notice();                           // "" or what happened (for alerts); cleared by clearNotice()
String badVersion();                       // the version that was rolled back, so it isn't reinstalled
void clearNotice();

}  // namespace rollback
