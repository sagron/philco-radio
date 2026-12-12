#pragma once
// Weather alerts and weather radio. Alerts for the radio's own location come from the National
// Weather Service (api.weather.gov, US only), checked every two minutes. What happens for each
// alert type is set by an admin (lib/core/wx_alerts.h): every alert shows on every screen,
// signed in or not, guests too; some also sound (the alert tone and a spoken alert, at the alert
// volume), wake the radio, or flash the lights; quiet hours hold back the sound unless an alert
// breaks through. Anyone can silence the sound.
//
// Weather radio: with a weather-band receiver (Si4743) it plays live; otherwise a NOAA Weather
// Radio stream (its address set by an admin) plays like a source, and a woken radio plays it. A
// second receiver (wxwatch) listens all the time and decodes the station's SAME data, so on-air
// alerts are named, filtered by county, and end when the station says so.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace wxalerts {

void begin();
void loop(uint32_t now);
void addState(JsonObject d);   // d["wxAlerts"]: the active alerts (everyone sees them)
void addConfig(JsonObject o);  // the settings (admins; not in guests' state)
bool setConfig(JsonVariantConst in, String& err);
void silence();                // stop the sound now; the alerts stay on the screens
void userActed();              // someone used the radio: one powered up for an alert stays on
void test();                   // a test alert, as a Tornado Warning would act (admins)
bool playStream();             // the weather radio stream (false: none set)
void streamStopped();          // something else was picked
bool streamPlaying();
bool flashing(uint32_t now, bool& warning);  // the lights flash for an alert (warning: red, else amber)
// A power cut began (true) or ended: a broadcast that's playing moves to the board's own speaker,
// or back to the WiiM (src/outage.cpp).
void outageChanged(bool out);
void importJson(JsonObjectConst o);  // a backup file from before format 2

}  // namespace wxalerts
