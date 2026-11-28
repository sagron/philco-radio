#pragma once
// What each front-panel button and knob does, configurable from the app (/controls.json).
// Pure C++, unit-tested on a PC.
//
// Actions are written as short names: "power", "am", "amfm", "station:FM:97300", ...
#include <stdint.h>

#include <string>

#include "bands.h"

namespace philco {

enum class Action : uint8_t {
  None,
  Power,         // on/off
  Restart,       // restart the controller (always needs a 10 s hold)
  BandAM,        // AM; tapping again while on AM jumps to the next favorite
  BandSW,
  BandFM,
  FlipAMFM,      // AM <-> FM (from anything else: FM)
  CycleBands,    // AM -> SW -> FM -> AM
  Phono,
  Bluetooth,
  Usb,
  Network,       // network music library (DLNA)
  Internet,      // Internet tab stations (last one played)
  RadioPhono,    // the original 46-1209 key: Phono, or back to the radio band if on Phono
  StoreStation,  // hold on a key: that key now tunes the current station (like setting a car radio)
  Music,         // USB if a drive is in, otherwise the network library
  Favorite,      // save / remove the current station as a favorite
  NextFavorite,
  NextStation,
  PrevStation,
  Mute,
  Pair,          // Bluetooth pairing (3 s hold)
  Sleep,         // sleep timer: off -> 15 -> 30 -> 60 -> off
  ResetTreble,   // back to the sound profile's level
  ResetBass,
  Station,       // a fixed station, like the original Philco preset keys (band + kHz)
  COUNT
};

// Band: a band selector like the original 3-position switch (one band per click, AM → SW → FM).
enum class KnobTurn : uint8_t { None, Volume, Treble, Bass, Tune, Band, COUNT };
enum class HeldTurn : uint8_t { None, Profile, COUNT };  // turning while the knob is pushed in

struct Binding {
  Action action = Action::None;
  Band band = Band::FM;  // Station only
  uint32_t khz = 0;      // Station only
};

struct KnobConfig {
  KnobTurn turn = KnobTurn::None;
  Binding tap, hold;
  HeldTurn heldTurn = HeldTurn::None;
};

constexpr int MAX_KEYS = 8;   // MCP23017 pins 0-7
constexpr int KNOBS = 4;      // upper left, lower left, upper right, lower right

struct ControlMap {
  uint8_t keyCount = 6;
  Binding keyTap[MAX_KEYS], keyHold[MAX_KEYS];
  KnobConfig knob[KNOBS];
  bool drawerOpensPhono = true;
};

// Default layout for the 6-key, 4-knob panel: Power, AM, SW, FM, Phono, Bluetooth;
// volume, treble, bass, tuning.
ControlMap defaultControls();

// "station:FM:97300" etc. parseBinding returns false for unknown text (and leaves None).
bool parseBinding(const std::string& s, Binding& out);
std::string formatBinding(const Binding& b);
bool parseKnobTurn(const std::string& s, KnobTurn& out);
const char* knobTurnName(KnobTurn t);
bool parseHeldTurn(const std::string& s, HeldTurn& out);
const char* heldTurnName(HeldTurn t);

// How long a hold must last for this action (Restart 10 s, Pair 3 s, else 1.5 s).
uint32_t holdMsFor(Action a);
// Does this action do something while the radio is off (and switch it on)?
bool actionWakes(Action a);

}  // namespace philco
