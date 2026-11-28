#pragma once
// Bench bring-up: the app's Hardware test screen. While active, the front panel is only
// reported (not acted on), the dial lights show test patterns and the relays follow the
// test switches. Ends from the app, or by itself after 10 minutes without app activity.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "inputs.h"

namespace selftest {

enum class Leds : uint8_t { Off, White, Red, Green, Blue, SwZone, AmZone, Chase };

bool active();
void start();
void stop();
void loop(uint32_t now, const InputEvents& ev);  // instead of the normal front panel
void command(JsonVariantConst d);                // {"cmd":"test", "action":..., ...}
void addStatus(JsonObject o);
Leds leds();

}  // namespace selftest
