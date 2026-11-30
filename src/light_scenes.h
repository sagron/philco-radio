#pragma once
// Lighting scenes: named looks for all the lights — dial brightness, the drawer light, the
// back-wall glow, and the color and effect for every mode — picked in the app or by voice ("Alexa, turn on Shantyman
// Night"). Six come built in; save the current look as a new one or over an old one.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace scenes {

void begin();
int count();
String name(int i);
int current();                          // the scene in use, or -1 once a light setting changes
bool apply(int i);
bool applyByName(const char* n);
bool ensureBuiltIn(const char* n);     // a built-in look missing from the list comes back (true if there)
bool save(const char* name);            // the current look; same name replaces it (max 16)
bool remove(int i);
void reset();                           // back to the built-in scenes
void changed();                         // a light setting changed by hand: no scene is current
void addStatus(JsonObject o);           // {list:[names], current}
void exportJson(JsonArray out);         // for backups
void importJson(JsonArrayConst in);
void restore(JsonArrayConst in);       // from a backup: import and save

}  // namespace scenes
