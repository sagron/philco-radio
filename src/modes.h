#pragma once
// Modes: one tap (or "Alexa, turn on Shantyman Party") sets up the whole radio: a lighting
// scene, something to play (a genre, an internet station, a dial station, or whatever's on), and
// optionally the sound profile, volume and a sleep timer. Anyone can turn a mode on, guests too
// (a guest's volume stays within the guest limit); members and admins create and edit them.
// Five come built in: Classic, Party, Dinner, Bedtime and Sexy time.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace modes {

void begin();
int count();
String name(int i);
int current();                                // the mode last turned on, or -1 once something changes
bool apply(int i, bool guest);
bool applyByName(const char* n, bool guest);
// {name, scene, music: keep|genre|internet|station|radio, value, profile, volume (-1 keep), sleep (0 keep)};
// the same name replaces a mode. Returns false with a reason.
bool save(JsonVariantConst m, String& err);
bool remove(int i);
void reset();                                 // back to the built-in modes
void changed();                               // something was changed by hand: no mode is current
void addStatus(JsonObject o);                 // {list:[{…}], current}
void exportJson(JsonArray out);               // for backups
void restore(JsonArrayConst in);

}  // namespace modes
