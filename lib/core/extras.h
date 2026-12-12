#pragma once
// Small pieces of logic behind firmware updates, stream checks, the tuning feel and the
// alarm. Pure C++, unit-tested on a PC.
#include <stdint.h>

#include <string>

namespace shantyman {

// ---- firmware updates
// True if release tag `latest` ("v0.3.0") is newer than the running version.
// Development builds ("dev", "dev-1a2b3c4") always count as older than any release.
bool versionNewer(const std::string& latest, const std::string& running);

// Release channels. Stable: tagged releases ("v0.3.0"). Development: a build of every change to
// main, numbered by its commit count ("dev.57"; a build made on a laptop is "dev.57+1a2b3c4").
enum class UpdateChannel : uint8_t { Stable, Dev };
// A development build's number; -1 if `v` isn't one.
long devBuild(const std::string& v);
// What the radio does with `latest`, the newest build on its channel, while running `running`:
// offered: shown with an Update button; automatic: may install by itself at night.
// Only a newer build of the channel the radio is already running installs by itself, so a radio
// never goes back in time on its own; moving to the other channel is offered but needs a tap.
struct UpdateOffer {
  bool offered;
  bool automatic;
};
UpdateOffer updateOffer(const std::string& latest, const std::string& running, UpdateChannel channel);

// ---- stream checks
// Does an HTTP Content-Type look like a playable stream (audio, or a playlist / HLS index
// that the WiiM follows)? Parameters like "; charset=" are ignored.
bool isStreamContentType(const std::string& contentType);

// ---- tuning feel
// The WiiM plays one source at a time, so stations can't be mixed with static. Instead the
// static's loudness follows the dial: full between stations, quieter as the pointer nears
// one, as if its signal were starting to push the noise down.
//   distanceKhz: to the nearest station on air (-1 = none on the band)
//   snapKhz: the band's snap distance (where the dial locks onto a station)
// Returns a gain 0..1 applied to the listening volume while static plays.
float staticGain(long distanceKhz, uint32_t snapKhz);
constexpr float STATIC_GAIN_FAR = 0.55f;   // static between stations, relative to volume
constexpr float STATIC_GAIN_NEAR = 0.2f;   // right next to a station

// Smooth 0..1 ramp (fade-in when a station arrives, alarm volume ramp).
float easeRamp(uint32_t elapsedMs, uint32_t durationMs);

// ---- alarm
struct Alarm {
  bool enabled = false;
  uint16_t minute = 7 * 60;  // local minutes since midnight
  uint8_t days = 0x3E;       // bit per weekday, bit 0 = Sunday (default Mon-Fri)
};
// Should the alarm fire at this local minute/day? `lastFiredDay` (local day number) stops it
// firing twice the same morning; `localDay` is any increasing per-day counter.
bool alarmDue(const Alarm& a, int localMinute, int localWday, int32_t localDay, int32_t lastFiredDay);
// Minutes until the next alarm from now (local), -1 if disabled or no days set.
int minutesUntilAlarm(const Alarm& a, int localMinute, int localWday);

}  // namespace shantyman
