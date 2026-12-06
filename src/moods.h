#pragma once
// Moods: one tap (or "Alexa, turn on Shantyman Party") sets up the whole radio: a lighting
// scene, something to play (a genre, an internet station, a dial station, the dial, or whatever's
// on), and optionally the sound profile, volume and a sleep timer.
//
// Like scenes, a mood belongs to the radio (the five built-ins: Classic, Party, Dinner, Bedtime,
// Romantic, and ones saved for everyone) or to the profile that saved it, which can share it with
// everyone, guests too. Each has an id that never changes; names are unique within what anyone
// can see (voice picks by name). Anyone who can see a mood can turn it on (a guest's volume stays
// within the guest limit); its owner, or for the radio's moods any member, edits it; admins any.
#include <Arduino.h>
#include <ArduinoJson.h>

#include <string>
#include <vector>

namespace moods {

using Mine = std::vector<std::string>;  // the profiles a command speaks for

void begin();
int count();
String name(int i);
// maxVol: the loudest the mood may set (guests' or a kids profile's limit).
bool applyId(const char* id, const Mine& mine, int maxVol = 100);
// {id?, name, scene (scene id or ""), music: keep|genre|internet|station|radio, value, profile,
//  volume (-1 keep), sleep (0 keep), shared}. Without id: a new mood owned by mine[0] (the
// radio's if none). Returns the id, or "" with a reason.
String save(JsonVariantConst m, const Mine& mine, bool admin, String& err);
bool removeId(const char* id, const Mine& mine, bool admin, String& err);
bool setShared(const char* id, bool shared, const Mine& mine, bool admin, String& err);
void dropOwner(const char* owner);            // a profile was removed
void reset();                                 // the radio's moods back to the built-ins (profiles keep theirs)
void addStatus(JsonObject o);                 // everyone's: {list:[{…}], current: id}
bool end();                                   // the mood on now ends: lights back as they were before it
void powerChanging();                         // the radio turns on or off: a mood on now ends
String currentId();                           // the mood on now ("" for none)
String stepId(int dir);                       // the next (dir 1) or previous mood everyone can see, in season
void mineJson(const Mine& mine, JsonArray out);  // these profiles' own (not shared)
void forVoice(JsonArray everyone, JsonObject byProfile);  // [{id, name}] for Alexa and Google
void exportJson(JsonArray out);               // for backups
void restore(JsonArrayConst in);

}  // namespace moods
