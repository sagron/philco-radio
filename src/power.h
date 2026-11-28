#pragma once
// Soft power: IoT Power Relay (Fosi + turntable outlets), sub speaker relay sequencing,
// WiiM mute, and turntable platter detection with the INA219.
#include <Arduino.h>

namespace power {

void begin();
void on();
void off();
void update(uint32_t now);  // drives the relays; call every loop
bool turntableRunning();
bool audioReady();          // Fosi settled and audio unmuted
bool inaPresent();
float currentMa();          // INA219 reading (turntable motor), 0 if absent
// Self-test: drive the relays directly (sequencer ignored) until released.
void testRelays(bool outlet, bool sub);
void releaseTest();

}  // namespace power
