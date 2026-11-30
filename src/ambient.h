#pragma once
// Ambient lights: the back-wall glow and the floor glow. Each has its own on/off, color,
// effect and brightness, lights while the radio is on (or always, as a lamp), is part of the
// lighting scenes, and is a light device for Alexa and Google once its LEDs are fitted.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "light_fx.h"

enum AmbientId : uint8_t { AMB_BACK, AMB_FLOOR, AMB_COUNT };
inline const char* ambName(int a) { return a == AMB_FLOOR ? "floor" : "back"; }
inline int ambFromName(const char* n) { return n && !strcmp(n, "floor") ? AMB_FLOOR : !strcmp(n ? n : "", "back") ? AMB_BACK : -1; }

struct AmbientLight {
  bool on = false;      // off in Classic, on in most other scenes
  bool always = false;  // stay lit with the radio off
  uint8_t bright = 120;
  uint32_t color = 0x2A0A00FF;  // 0xRRGGBBWW, warm white
  uint8_t fx = 0, amt = 60, spd = 50;

  // JSON form: {on, always, bright, color, fx, amt, spd}; `withAlways` false for scenes.
  void toJson(JsonObject o, bool withAlways = true) const {
    o["on"] = on;
    if (withAlways) o["always"] = always;
    o["bright"] = bright;
    o["color"] = color;
    o["fx"] = shantyman::lightFxName((shantyman::LightFx)fx);
    o["amt"] = amt;
    o["spd"] = spd;
  }
  void fromJson(JsonObjectConst o) {
    on = o["on"] | on;
    always = o["always"] | always;
    bright = constrain((int)(o["bright"] | (int)bright), 5, 255);
    color = o["color"] | color;
    shantyman::LightFx f;
    if (shantyman::lightFxFromName(o["fx"] | "", f)) fx = (uint8_t)f;
    amt = constrain((int)(o["amt"] | (int)amt), 0, 100);
    spd = constrain((int)(o["spd"] | (int)spd), 0, 100);
  }
};
