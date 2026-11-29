#pragma once
// Link to the home hub (ESP32-P4 board, Stage 1.6) over a wired UART.
// The hub serves the app over HTTPS, signs people in and keeps profiles and guest links; this
// radio stays the source of truth. Protocol: lib/core/link_proto.h.
//  - hub says hello  → we answer with Wi-Fi details and the name it should take (music.local);
//                      we move to <name>-controller.local while the hub is there
//  - state / music   → pushed to the hub whenever the app would get them
//  - cmd {r, c}      → queued like a WebSocket command, with the sender's role
//  - req {id, r, …}  → an /api request, answered by this radio's own web server (loopback)
#include <Arduino.h>

namespace hub {

void begin();
bool alive();                       // heard from the hub in the last 10 s
void sendState(const String& json);
void sendMusic(const char* json);

}  // namespace hub
