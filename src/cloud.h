#pragma once
// Alexa and Google Assistant through the Shantyman voice service (see cloud/README.md).
// An admin taps "Set up voice control": the radio makes its own key, and the service gives it an
// AWS IoT identity (a thing and a certificate for that key). From then on the radio keeps one
// outgoing MQTT connection to AWS IoT Core (TLS, port 8883): voice commands arrive on
// shantyman/<thing>/cmd, and the radio reports its state to the thing's shadow. Nothing connects
// in to the radio. Commands from the cloud are limited to everyday controls.
//
// People link Alexa or Google TV-style: signed in to the app, they get a code for one of their
// profiles and type it when the Alexa or Google Home app asks. Each link reaches this radio with
// that profile (its favorites); members see and disconnect their own links, admins everyone's.
#include <Arduino.h>
#include <ArduinoJson.h>

#include <string>

namespace cloud {

// A call to the voice service's radio API as this radio (adds its id and secret). False with a
// reason if it isn't set up, can't be reached, or refused.
bool radioCall(const char* op, JsonDocument& body, JsonDocument& reply, String& err);
String secureName();  // this radio's own internet name once it has a certificate for it and the name works here
String radioId();     // this radio's own random id (find my radio, following it to a new address)
String serviceUrl();  // the voice service, which hosts Find my radio
void begin();
void loop(uint32_t now);  // main loop: copies what the assistants should know

// Admin settings (POST /api/cloud): {on, name, service, setup:true, forget:true}. Also restores
// the radio's identity from a backup. Returns false with a reason.
bool configure(JsonVariantConst d, String& err);
void addStatus(JsonObject o);   // for every signed-in screen: no codes, keys or secrets
void exportJson(JsonObject o);  // for the backup file (with the key)
String voiceName();             // what Alexa and Google call the radio ("Shantyman")

// Per account (GET/POST /api/voice): status, this account's code, links it may see.
void voiceJson(const std::string& acct, bool admin, JsonObject o);
bool requestCode(const std::string& acct, const std::string& prof, const std::string& profName, String& err);
bool requestUnlink(const std::string& link, const std::string& acct, bool admin, String& err);
// The same link, another profile of the account that made it (the caller checked the profile and its PIN).
bool requestReprofile(const std::string& link, const std::string& acct, bool admin, const std::string& prof, const std::string& profName,
                      String& err);
std::string linkAccount(const std::string& link);  // "" if it isn't on this radio
void requestRefresh();

// Is this command allowed from the cloud? (everyday controls only; host-tested list)
bool allowed(const char* cmd);

}  // namespace cloud
