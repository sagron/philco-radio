#pragma once
// Light zones: up to 8 of the owner's own lights besides the dial and drawer: LED strips on the
// chain (a back-wall glow, a shelf, under a cabinet...) or plain dimmable lamps on a pin. Each has a
// name, its own on/off, color, effect and brightness (once for the radio's on look and once for its
// off look, see LightLook), is part of the lighting scenes, and is a light for Alexa and Google once fitted.
// Zone ids never change: "back" and "floor" (kept from the first builds) and z2..z7.
#include <Arduino.h>
#include <ArduinoJson.h>

#include "led_layout.h"
#include "light_fx.h"

constexpr int AMB_COUNT = shantyman::LIGHT_ZONES;
enum AmbientId : uint8_t { AMB_BACK, AMB_FLOOR };
inline const char* ambName(int a) {
  static const char* const IDS[AMB_COUNT] = {"back", "floor", "z2", "z3", "z4", "z5", "z6", "z7"};
  return a >= 0 && a < AMB_COUNT ? IDS[a] : "";
}
inline int ambFromName(const char* n) {
  for (int a = 0; a < AMB_COUNT; a++) if (n && !strcmp(n, ambName(a))) return a;
  return -1;
}
enum class AmbOut : uint8_t { Strip, Lamp };  // LEDs on the chain, or one dimmable lamp on a pin

struct AmbientLight {
  // The look (part of scenes)
  bool on = false;      // off in Classic, on in most other scenes
  bool always = false;  // old builds: stay lit with the radio off (now the off look; read once, to move it)
  uint8_t bright = 120;
  uint32_t color = 0x2A0A00FF;  // 0xRRGGBBWW, warm white
  uint8_t fx = 0, amt = 60, spd = 50;
  // The setup (what's fitted)
  bool used = false;     // set up in the app
  char name[25] = "";    // as the owner calls it ("Shelf", "Back wall")
  uint16_t leds = 0;     // strip: how many LEDs
  bool rev = false;      // strip: wired against its direction
  AmbOut out = AmbOut::Strip;
  int8_t pin = -1;       // lamp: the controller pin (PWM)
  int8_t dataPin = -1;   // strip: its own data pin (-1: continues the main chain after the drawer)
  bool rgb = false;      // strip on its own pin: 3-color (WS2812B and the like) instead of RGBW

  // Take another's look (from a scene), keeping this zone's own setup and its "always" setting.
  void setLook(const AmbientLight& o) {
    on = o.on; bright = o.bright; color = o.color; fx = o.fx; amt = o.amt; spd = o.spd;
  }
  bool fitted() const { return used && (out == AmbOut::Lamp ? pin >= 0 : leds > 0); }

  // JSON form: {on, always, bright, color, fx, amt, spd}; `withAlways` false for scenes.
  void toJson(JsonObject o, bool withAlways = false) const {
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
  // Setup: {id, name, leds, rev, out: "strip"|"lamp", pin, dataPin, rgb}
  void setupJson(JsonObject o, int a) const {
    o["id"] = ambName(a);
    o["name"] = name;
    o["leds"] = leds;
    if (rev) o["rev"] = true;
    o["out"] = out == AmbOut::Lamp ? "lamp" : "strip";
    if (pin >= 0) o["pin"] = pin;
    if (dataPin >= 0) o["dataPin"] = dataPin;
    if (rgb) o["rgb"] = true;
  }
  void fromSetup(JsonObjectConst o) {
    used = true;
    const char* n = o["name"] | "";
    size_t k = 0;
    for (; *n && k < sizeof name - 1; n++) if ((unsigned char)*n >= 0x20 && *n != '"' && *n != '<') name[k++] = *n;
    name[k] = 0;
    leds = constrain((int)(o["leds"] | 0), 0, 300);
    rev = o["rev"] | false;
    out = !strcmp(o["out"] | "strip", "lamp") ? AmbOut::Lamp : AmbOut::Strip;
    pin = (int8_t)constrain((int)(o["pin"] | -1), -1, 54);
    dataPin = out == AmbOut::Strip ? (int8_t)constrain((int)(o["dataPin"] | -1), -1, 54) : -1;
    rgb = dataPin >= 0 && (o["rgb"] | false);
  }
};
