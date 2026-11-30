#pragma once
// Alexa / Google Assistant (cloud.cpp): what the cloud may ask the radio to do, and the name
// the assistants use for it. Host-tested.
#include <string>

namespace shantyman {

// Everyday controls only: power, volume, mute, source, tuning, stations, tracks, play/pause,
// sound profile, bass/treble/sub, sleep timer, and all the lights (brightness, color, effect,
// drawer light, lighting scenes). Never settings, accounts,
// network, firmware or guests.
bool voiceCommandAllowed(const char* cmd);

// 1–30 characters: letters, digits, spaces, apostrophes, dashes; not blank.
bool validVoiceName(const std::string& name);

}  // namespace shantyman
