#pragma once
// The board's microSD slot. FAT32 and exFAT (cards over 32 GB come formatted exFAT, which the
// framework's own SD support can't open). The card is optional: without one, everything that
// would use it falls back to the radio's own flash (src/storage.cpp).
#include <Arduino.h>
#include <FS.h>

namespace sdcard {

// Power the slot and open the card's file system. False if there's no card, or no file system on it
// (present() then says whether a card answered at all). Safe to call again: a no-op while open.
bool begin();
// Close the file system and switch the card off, ready to take out. Files open on it stop working.
void end();
// Watches for the card being taken out (call from the main loop).
void loop(uint32_t now);

bool present();  // a card answered
bool ready();    // its file system is open: fs() works
fs::FS& fs();    // paths like "/voices/x/am.mp3"
const char* type();       // "exFAT", "FAT32", "FAT16" ("" when not ready)
const char* lastError();  // why begin() failed, in plain words ("" if it didn't)
uint64_t totalBytes();
int64_t freeBytes();      // -1 while still being counted (a few seconds on a big card)
void spaceChanged();      // after writing or deleting a lot: count the free space again
uint32_t generation();    // changes whenever the card goes away or is opened again

// Erase the card and make a new file system on it: FAT32 up to 32 GB, exFAT above (the SD
// standard's choice, and what cameras and computers expect). Slow on big cards: call from a task.
bool format(String& err);

}  // namespace sdcard
