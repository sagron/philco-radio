#pragma once
// Alexa and Google Assistant through AWS (see cloud/README.md). The radio keeps one outgoing
// MQTT connection to AWS IoT Core (TLS on port 8883, identified by its own certificate): voice
// commands arrive on shantyman/<thing>/cmd, and the radio reports its state to the thing's shadow,
// which the Lambda function reads to answer "what's playing" and to list stations. Nothing
// connects in to the radio. Commands from the cloud are limited to everyday controls.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace cloud {

void begin();
void loop(uint32_t now);  // main loop: copies what the assistants should know
// Settings from the app (POST /api/cloud, admin): {on, name, endpoint, thing, cert, key}.
// Empty cert/key keep the saved ones. Returns false with a reason.
bool configure(JsonVariantConst d, String& err);
void addStatus(JsonObject o);   // settings without the key + connected / last error
void exportJson(JsonObject o);  // for the backup file (with the key)
String voiceName();             // what Alexa and Google call the radio ("Shantyman")

// Is this command allowed from the cloud? (everyday controls only; host-tested list)
bool allowed(const char* cmd);

}  // namespace cloud
