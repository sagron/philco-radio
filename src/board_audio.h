#pragma once
// The P4 board's own speaker (the 8 Ω speaker that came with the board, on its ES8311 codec and
// NS4150B amp). Used in a power cut, when the WiiM is off (src/outage.cpp): the alert tone, made
// here, then the live weather broadcast from the Si4743 (the samples src/wxwatch.cpp already takes
// at 16 kHz for SAME). The broadcast itself carries the spoken alert, so no clips are decoded here.
// Everything runs at 16 kHz mono; the codec and its I2S line start the first time they're needed.
#include <Arduino.h>

namespace boardaudio {

void begin();                // at start-up: the amp held off (its enable pin low)
bool probe();                // at start-up, once I2C is up: does the codec answer? (nothing started)
bool present();              // the codec answered
// The alert tone (three two-tone beeps, about 2 s), then the live broadcast if it's on. volume 0-100.
void alert(int volume);
// The live weather broadcast to the speaker (on), or not.
void live(bool on, int volume);
// The weather receiver's samples (16 kHz), from its audio task: kept only while live is on.
void feed(const int16_t* pcm, size_t n);
void stop();                 // silence now: the tone and the broadcast
bool playing();              // the tone or the broadcast is going to the speaker

}  // namespace boardaudio
