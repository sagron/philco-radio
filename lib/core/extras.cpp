#include "extras.h"

#include <ctype.h>
#include <stdlib.h>

namespace shantyman {

// "v1.2.3" / "1.2" -> parts; false if it isn't a release version.
static bool parseVersion(const std::string& s, long out[3]) {
  size_t i = (!s.empty() && (s[0] == 'v' || s[0] == 'V')) ? 1 : 0;
  out[0] = out[1] = out[2] = 0;
  for (int part = 0; part < 3; part++) {
    if (i >= s.size() || !isdigit((unsigned char)s[i])) return part > 0;
    long n = 0;
    for (int digits = 0; i < s.size() && isdigit((unsigned char)s[i]); digits++) {
      if (digits == 9) return false;  // no release has a part that long (and it would overflow)
      n = n * 10 + (s[i++] - '0');
    }
    out[part] = n;
    if (i < s.size() && s[i] == '.') i++;
    else return i == s.size() || s[i] == '-' || s[i] == '+';
  }
  return true;
}

bool versionNewer(const std::string& latest, const std::string& running) {
  long a[3], b[3];
  if (!parseVersion(latest, a)) return false;
  if (!parseVersion(running, b)) return true;  // dev build
  for (int i = 0; i < 3; i++)
    if (a[i] != b[i]) return a[i] > b[i];
  return false;
}

long devBuild(const std::string& v) {
  if (v.compare(0, 4, "dev.") != 0) return -1;
  size_t i = 4;
  long n = 0;
  int digits = 0;
  for (; i < v.size() && isdigit((unsigned char)v[i]); i++, digits++) {
    if (digits == 9) return -1;
    n = n * 10 + (v[i] - '0');
  }
  if (!digits || (i < v.size() && v[i] != '+')) return -1;
  return n;
}

UpdateOffer updateOffer(const std::string& latest, const std::string& running, UpdateChannel channel) {
  long r[3];
  if (channel == UpdateChannel::Stable) {
    if (devBuild(latest) >= 0 || !parseVersion(latest, r)) return {false, false};
    if (devBuild(running) < 0 && parseVersion(running, r)) {  // on a release: a newer one
      bool newer = versionNewer(latest, running);
      return {newer, newer};
    }
    return {true, false};  // a development build: moving to the release needs a tap
  }
  long l = devBuild(latest), n = devBuild(running);
  if (l < 0) return {false, false};
  if (n >= 0) return {l > n, l > n};
  return {true, false};  // a release (or an older kind of build): moving to development needs a tap
}

bool isStreamContentType(const std::string& ct) {
  std::string t;
  for (char c : ct) {
    if (c == ';') break;
    if (!isspace((unsigned char)c)) t += (char)tolower((unsigned char)c);
  }
  if (t.compare(0, 6, "audio/") == 0) return true;
  static const char* const ok[] = {"application/ogg", "application/x-mpegurl", "application/vnd.apple.mpegurl",
                                   "application/pls+xml", "video/mp2t", "application/octet-stream"};
  for (const char* o : ok)
    if (t == o) return true;
  return false;
}

float staticGain(long distanceKhz, uint32_t snapKhz) {
  if (distanceKhz < 0 || snapKhz == 0) return STATIC_GAIN_FAR;
  // Fade over three snap distances beyond the point where the dial locks on.
  float span = 3.0f * snapKhz;
  float x = (float)(distanceKhz - (long)snapKhz) / span;
  if (x <= 0) return STATIC_GAIN_NEAR;
  if (x >= 1) return STATIC_GAIN_FAR;
  return STATIC_GAIN_NEAR + (STATIC_GAIN_FAR - STATIC_GAIN_NEAR) * x;
}

float easeRamp(uint32_t elapsedMs, uint32_t durationMs) {
  if (durationMs == 0 || elapsedMs >= durationMs) return 1.0f;
  float x = (float)elapsedMs / durationMs;
  return x * x * (3 - 2 * x);  // smoothstep
}

bool alarmDue(const Alarm& a, int localMinute, int localWday, int32_t localDay, int32_t lastFiredDay) {
  if (!a.enabled || localMinute < 0 || localWday < 0) return false;
  if (localDay == lastFiredDay) return false;
  if (!(a.days >> localWday & 1)) return false;
  // Fire in the alarm minute, or up to 2 minutes late (a slow loop, a restart).
  int late = localMinute - (int)a.minute;
  return late >= 0 && late <= 2;
}

int minutesUntilAlarm(const Alarm& a, int localMinute, int localWday) {
  if (!a.enabled || !(a.days & 0x7F) || localMinute < 0 || localWday < 0) return -1;
  for (int d = 0; d <= 7; d++) {
    int wd = (localWday + d) % 7;
    if (!(a.days >> wd & 1)) continue;
    int m = d * 1440 + (int)a.minute - localMinute;
    if (m > 0) return m;
  }
  return -1;
}

}  // namespace shantyman
