#pragma once
// Devices in Home Assistant that moods switch: the radio calls Home Assistant's REST API with a
// long-lived access token (made under your profile in Home Assistant). Works with anything Home
// Assistant controls, Matter devices included. Lights, switches and scenes only. A mood turns its
// devices on (or off) when it starts and, if it says so, back off when it ends: when another mood
// starts or the radio is switched on or off. A later build can add the radio's own Matter
// controller (custom hardware) as a second way to switch them, behind the same mood setting.
#include <Arduino.h>
#include <ArduinoJson.h>

#include <string>
#include <vector>

namespace halinks {

struct Link {
  String id;     // Home Assistant entity id, e.g. "light.christmas_tree"
  bool on = true;
};

void begin();
void configure(JsonVariantConst d);  // {url, token} ("" keeps the saved token), {clear: true} forgets both
void addStatus(JsonObject o);        // {url, token: bool, ok, error}; never the token itself
void exportJson(JsonObject o);       // backup: the address only (the token is a password: not in backups)
void listDevices();                  // in the background; answers with {"type":"haDevices", ...} to the app
void test();                         // in the background; updates the status

// Validates an entity id for a mood: "light.x", "switch.x" or "scene.x" (lowercase, digits, _).
bool validEntity(const String& id);
// A mood started: its own devices switch as set; the last mood's devices that should go back off do,
// unless this mood turns them on too.
void moodStarted(const std::vector<Link>& links, bool offWhenEnds);
void moodEnded();  // the radio switched on or off: the last mood's devices that should go back off do

}  // namespace halinks
