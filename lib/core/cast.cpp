#include "cast.h"

#include <ctype.h>

namespace shantyman {

Cast castKind(int mode, const std::string& vendor) {
  std::string v;
  for (char c : vendor) v += (char)tolower((unsigned char)c);
  auto has = [&v](const char* w) { return v.find(w) != std::string::npos; };
  // The vendor names the app when the firmware reports it.
  if (has("chromecast") || has("google")) return Cast::GoogleCast;
  if (has("alexa") || has("amazon")) return Cast::Alexa;
  if (has("airplay")) return Cast::AirPlay;
  if (has("spotify")) return Cast::Spotify;
  if (has("tidal")) return Cast::Tidal;
  switch (mode) {
    case 1: return Cast::AirPlay;
    case 2: return Cast::Dlna;
    case 31: return Cast::Spotify;
    case 32: return Cast::Tidal;
    case 99: return Cast::Multiroom;  // following another WiiM
    default: break;
  }
  if (mode <= 0) return Cast::None;                // idle
  if (mode >= 10 && mode <= 19) return Cast::None;  // the WiiM's own playback: the radio's stream URLs
  if (mode >= 40 && mode <= 59) return Cast::None;  // inputs: line-in (phono), Bluetooth, optical, USB…
  return Cast::App;                                // some other app or service
}

const char* castLabel(Cast c) {
  switch (c) {
    case Cast::GoogleCast: return "Google Cast";
    case Cast::Alexa: return "Alexa";
    case Cast::AirPlay: return "AirPlay";
    case Cast::Spotify: return "Spotify";
    case Cast::Tidal: return "TIDAL";
    case Cast::Dlna: return "A music app";
    case Cast::Multiroom: return "Another WiiM";
    case Cast::App: return "Another app";
    case Cast::None: break;
  }
  return "";
}

}  // namespace shantyman
