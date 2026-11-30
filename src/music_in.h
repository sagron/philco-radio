#pragma once
// Line-level audio in (PCM1808 over I2S) for music-synced dial lights. Runs in its own task;
// with no ADC fitted it simply reports nothing present.
#include "music_vis.h"

namespace music {
void begin();
shantyman::MusicFeatures features();  // latest, safe to call from any task
}
