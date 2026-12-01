#include "voice_logic.h"

#include <cctype>
#include <cstring>

namespace shantyman {

bool voiceCommandAllowed(const char* cmd) {
  if (!cmd) return false;
  static const char* const ok[] = {"power", "volume", "mute", "source", "tune", "step", "next", "track",
                                   "playPause", "playInternet", "profile", "treble", "bass", "sub",
                                   "sleep", "brightness", "seek", "favorite", "lightScene", "lightColor",
                                   "lightFx", "drawerLight", "drawerBright", "backLight", "backBright", "floorLight", "zoneLight", "zoneBright",
                                   "floorBright", "favoriteN", "mood", nullptr};
  for (const char* const* p = ok; *p; p++)
    if (!strcmp(*p, cmd)) return true;
  return false;
}

bool validVoiceName(const std::string& n) {
  if (n.empty() || n.size() > 30 || n.front() == ' ' || n.back() == ' ') return false;
  bool letter = false;
  for (unsigned char c : n) {
    if (isalnum(c)) letter = true;
    else if (c != ' ' && c != '\'' && c != '-') return false;
  }
  return letter;
}

}  // namespace shantyman
