#pragma once
// Lighting scenes: named looks for all the lights — dial brightness, the drawer light, the
// back-wall glow, and the color and effect for every mode — picked in the app or by voice ("Alexa, turn on Shantyman
// Night"). Six come built in; save the current look as a new one or over an old one.
#include <Arduino.h>
#include <ArduinoJson.h>

#include <string>
#include <vector>

namespace scenes {

// Scenes belong to the radio (the built-ins, and ones saved for everyone) or to the profile that
// saved them; a profile's scene can be shared with everyone on the radio, guests too. Commands
// say which profiles they speak for ("mine": a screen's active profiles, or a voice link's).
using Mine = std::vector<std::string>;

void begin();
int count();
String name(int i);
int current();                          // the scene in use, or -1 once a light setting changes
const String* idOf(int i);              // its id (nullptr if none)
bool apply(int i);
bool applyId(const char* id, const Mine& mine);  // only one these profiles can see
bool ensureBuiltIn(const char* id);    // a built-in look missing from the list comes back (true if there)
// The current look as a new scene (owned by mine[0]; the radio's if none) or over scene `id`.
// Names are unique within what anyone sees. Returns the id, or "" with a reason.
// Over one of the radio's looks, a profile saves its own version (see overrides.h) unless an admin
// saves it for everyone.
String save(const char* name, const char* id, const Mine& mine, bool shared, bool admin, String& err, bool everyone = false);
bool rename(const char* id, const char* name, const Mine& mine, bool admin, String& err);
bool removeId(const char* id, const Mine& mine, bool admin, String& err);
bool setShared(const char* id, bool shared, const Mine& mine, bool admin, String& err);
void dropOwner(const char* owner);     // a profile was removed
void reset();                           // the radio's scenes back to the built-ins (profiles keep theirs)
void changed();                         // a light setting changed by hand: no scene is current
void setCurrentId(const String& id);    // mark a scene current without applying it ("" = none)
// The look chosen when the selected one is tapped: the radio's (its own or a shared look), or with
// forProfile that profile's own (any look it can see).
bool setDefault(const char* id, String& err, const String& forProfile = String());
String defaultId();                     // that look's id (Classic if it's gone)
void addStatus(JsonObject o);           // everyone's: {list:[{id, name, owner?, shared?}], current: id}
void mineJson(const Mine& mine, JsonArray out);  // these profiles' own (not shared)
void forVoice(JsonArray everyone, JsonObject byProfile);  // [{id, name}] for Alexa and Google
void exportJson(JsonArray out);         // for backups
void importJson(JsonArrayConst in);
void restore(JsonArrayConst in);       // from a backup: import and save

}  // namespace scenes
