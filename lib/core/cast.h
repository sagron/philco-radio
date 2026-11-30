#pragma once
// Music another app or assistant plays straight to the WiiM: Google Cast ("Hey Google, play jazz on
// Shantyman"), Alexa, AirPlay, Spotify/TIDAL Connect, a DLNA app or a WiiM multiroom group. The radio
// follows it (and can wake for it) instead of fighting it.
//
// Worked out from LinkPlay's getPlayerStatus "mode" and, where the firmware sends one, "vendor".
// Mode numbers are from community notes (pywiim, the LinkPlay API docs): VERIFY on the bench with
// the radio's log ("amp: mode N vendor '...'").
#include <stdint.h>

#include <string>

namespace shantyman {

enum class Cast : uint8_t { None, GoogleCast, Alexa, AirPlay, Spotify, Tidal, Dlna, Multiroom, App };

// None for the radio's own playback (its stream URLs, the WiiM's inputs) or nothing playing.
Cast castKind(int mode, const std::string& vendor);
const char* castLabel(Cast c);  // what the screens show: "Google Cast", "Alexa", "AirPlay"…

}  // namespace shantyman
