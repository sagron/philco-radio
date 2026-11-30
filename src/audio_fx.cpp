#include "audio_fx.h"

#include "app_state.h"
#include "extras.h"
#include "net_task.h"

namespace fx {

enum class Fade : uint8_t { None, Hold, In, Dip };
static constexpr float START_LEVEL = 0.15f;  // level a new stream starts at before fading in
static constexpr uint32_t DIP_MS = 250;

static float staticGain = 1.0f;
static Fade fade = Fade::None;
static uint32_t fadeAt = 0, fadeMs = 0;
static bool ramping = false;
static uint32_t rampAt = 0, rampMs = 0;
static int sent = -1;
static uint32_t lastSend = 0;
static bool urgent = false;

static float fadeFactor(uint32_t now) {
  switch (fade) {
    case Fade::None: return 1.0f;
    case Fade::Hold: return START_LEVEL;
    case Fade::In: {
      float k = shantyman::easeRamp(now - fadeAt, fadeMs);
      if (k >= 1.0f) fade = Fade::None;
      return START_LEVEL + (1.0f - START_LEVEL) * k;
    }
    case Fade::Dip: return 1.0f - (1.0f - START_LEVEL) * shantyman::easeRamp(now - fadeAt, DIP_MS);
  }
  return 1.0f;
}

void loop(uint32_t now) {
  if (!state.power || state.source != Source::Radio) {  // effects are for the radio only
    staticGain = 1.0f;
    if (fade != Fade::None) fade = Fade::None;
  }
  float k = staticGain * fadeFactor(now);
  if (ramping) {
    float r = shantyman::easeRamp(now - rampAt, rampMs);
    if (r >= 1.0f) ramping = false;
    k *= r;
  }
  int v = state.muted ? state.volume : (int)lroundf(state.volume * k);
  if (state.roomOutput && state.fixedVolume) v = 100;  // the receiver sets the loudness
  if (v == sent) return;
  // Effects step at most ~12 times a second (each step is an HTTP call to the amp).
  if (!urgent && now - lastSend < 80) return;
  urgent = false;
  lastSend = now;
  sent = v;
  net::setVolume(v);
}

void applyNow() {
  urgent = true;
  sent = -1;  // resend even if unchanged (the amp may have been changed elsewhere)
}

void setStaticGain(float g) {
  staticGain = g;
  if (g < 1.0f) fade = Fade::None;  // static replaces any station fade
  urgent = true;
}

void muteForStart() {
  staticGain = 1.0f;
  fade = Fade::Hold;
  urgent = true;
}

void fadeIn(uint32_t ms) {
  fade = Fade::In;
  fadeAt = millis();
  fadeMs = ms;
}

void dip() {
  if (fade == Fade::Dip || staticGain < 1.0f) return;
  fade = Fade::Dip;
  fadeAt = millis();
}

void startRamp(uint32_t ms) {
  ramping = true;
  rampAt = millis();
  rampMs = ms;
  urgent = true;
}

void cancelRamp() { ramping = false; }
int sentVolume() { return sent; }
bool shaping() { return ramping || fade != Fade::None || staticGain < 1.0f || (state.roomOutput && state.fixedVolume); }

}  // namespace fx
