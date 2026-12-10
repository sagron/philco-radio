#pragma once
// What each front-panel button and knob does, configurable from the app (/controls.json).
// Pure C++, unit-tested on a PC.
//
// Actions are written as short names: "power", "am", "amfm", "station:FM:97300", ...
#include <stdint.h>

#include <string>

#include "bands.h"

namespace shantyman {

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
  Station,       // a fixed station, like the original Shantyman preset keys (band + kHz)
  PlayPause,     // pause / resume what's playing (streams, Bluetooth, the library)
  VolumeUp,      // one step (for buttons; knobs turn volume directly)
  VolumeDown,
  Mood,          // turn on one mood ("mood:<id>")
  NextMood,      // step through the moods
  PrevMood,
  Lights,        // the radio's own lights on/off
  COUNT
};

// Band: a band selector like the original 3-position switch (one band per click, AM → SW → FM).
// Brightness: the radio's lights; Mood: one mood per click (or position, for a slider).
enum class KnobTurn : uint8_t { None, Volume, Treble, Bass, Tune, Band, Brightness, Mood, COUNT };
enum class HeldTurn : uint8_t { None, Profile, COUNT };  // turning while the knob is pushed in

struct Binding {
  Action action = Action::None;
  Band band = Band::FM;  // Station only
  uint32_t khz = 0;      // Station only
  std::string mood;      // Mood only: the mood's id
};

struct KnobConfig {
  KnobTurn turn = KnobTurn::None;
  Binding tap, hold;
  HeldTurn heldTurn = HeldTurn::None;
  // Like the original OFF-ON-TONE control: turning past the minimum switches the radio off,
  // and turning up from off switches it on (volume, treble or bass knobs).
  bool offAtMin = false;
  uint8_t feel = 2;  // haptic knobs: 0 free, 1 light, 2 medium, 3 firm
};

// Turn-to-off: given the knob's value, its minimum, the click direction and how many clicks
// have already gone past the minimum, what happens? (Two clicks past it, so a slightly
// over-eager turn to "all the way down" doesn't switch the radio off.)
enum class MinTurn : uint8_t { Adjust, Wait, Off };
// clicksNeeded: 2 for plain encoders; 1 for haptic knobs, whose off notch is its own firm click.
MinTurn minTurn(int value, int minimum, int dir, int& clicksPast, int clicksNeeded = 2);

constexpr int MAX_KEYS = 8;   // physical buttons (I/O expander pins 0-7 by default, or any GPIO)
constexpr int KNOBS = 4;      // knob slots: haptic, rotary encoder or slider/potentiometer each
constexpr int MAX_TOUCH = 6;  // buttons on the touchscreen display
constexpr int MAX_OVERRIDES = 24;
constexpr int MAX_IR = 24;     // learned remote-control buttons

// Where a button is wired. Expander: an MCP23017 pin; Gpio: a pin on the controller (to ground,
// pulled up); None: not fitted.
enum class WireSrc : uint8_t { Expander, Gpio, None };
// What a knob slot is. Auto: a haptic knob if one answers, else a rotary encoder on its pins.
// Pot: a slider or potentiometer on an analog pin (it sets a level directly, rather than stepping).
enum class KnobType : uint8_t { Auto, Encoder, Pot, None };

struct KeyWire { WireSrc src = WireSrc::Expander; int8_t pin = -1; };  // pin -1: the default (expander pin = key number)
struct KnobWire {
  KnobType type = KnobType::Auto;
  int8_t a = -1, b = -1;                 // encoder A/B, or the pot's analog pin (a); -1: config.h's default
  WireSrc push = WireSrc::Expander;      // the knob's push switch
  int8_t pushPin = -1;                   // -1: the default (expander pin 8 + slot)
  bool reversed = false;                 // turn direction (or the pot's ends) swapped
};

// In one mood, a control does something else (a knob that's volume normally and lighting at a
// party). target: 'k' key, 'n' knob, 't' touch button, 'r' remote button; idx is its number.
struct Override {
  std::string mood;
  char target = 'k';
  uint8_t idx = 0;
  bool hasTap = false, hasHold = false, hasTurn = false;
  Binding tap, hold;
  KnobTurn turn = KnobTurn::None;
};

struct ControlMap {
  uint8_t keyCount = 6;
  Binding keyTap[MAX_KEYS], keyHold[MAX_KEYS];
  KnobConfig knob[KNOBS];
  bool drawerOpensPhono = true;
  // Wiring and names (the app shows the names; empty = "Key 3", "Knob 2").
  KeyWire keyWire[MAX_KEYS];
  KnobWire knobWire[KNOBS];
  std::string keyName[MAX_KEYS], knobName[KNOBS];
  // Touchscreen buttons, shown on the display.
  uint8_t touchCount = 0;
  Binding touchTap[MAX_TOUCH], touchHold[MAX_TOUCH];
  std::string touchName[MAX_TOUCH];
  Override overrides[MAX_OVERRIDES];
  uint8_t overrideCount = 0;
  // An infrared remote: the receiver's pin (-1: none fitted) and the buttons learned from it, each
  // known by its code (ir_decode.h). Any remote works: a spare TV remote, a cheap universal one.
  int8_t irPin = -1;
  uint8_t irCount = 0;
  std::string irCode[MAX_IR], irName[MAX_IR];
  // A button with a hold action acts when it's let go (a tap) or once held long enough (the hold);
  // one without acts the moment it's pressed, and volume and stations step while it's held.
  Binding irTap[MAX_IR], irHold[MAX_IR];
};
// The remote button with this code (-1 if it hasn't been learned).
int irButton(const ControlMap& m, const std::string& code);
// Actions that keep stepping while a remote button is held (volume, stations).
bool actionSteps(Action a);

// What a control does now, in this mood (an override if there is one, else its own setting).
const Binding& tapFor(const ControlMap& m, char target, int idx, const std::string& mood);
const Binding& holdFor(const ControlMap& m, char target, int idx, const std::string& mood);
KnobTurn turnFor(const ControlMap& m, int knob, const std::string& mood);

// A slider or potentiometer: smooths the raw reading and reports a new level 0..1000 only when it
// has really moved (so a noisy pot doesn't keep nudging the volume). -1: no change.
struct PotFilter {
  float avg = -1;
  int last = -1;
  int update(int raw, int rawMax = 4095);
};
bool parseWireSrc(const std::string& s, WireSrc& out);
const char* wireSrcName(WireSrc w);
bool parseKnobType(const std::string& s, KnobType& out);
const char* knobTypeName(KnobType t);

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

}  // namespace shantyman
