#include "wake.h"

#include <Preferences.h>
#include <time.h>

#include "announce.h"
#include "app_state.h"
#include "audio_fx.h"
#include "calendar.h"
#include "commands.h"
#include "extras.h"
#include "radio.h"

namespace wake {

static int32_t lastFiredDay = INT32_MIN;
static Preferences prefs;

void applyTimeZone() {
  // The system clock stays UTC (shortwave schedules are UTC); only local-time lookups use TZ.
  setenv("TZ", state.tz.c_str(), 1);
  tzset();
}

void begin() {
  prefs.begin("alarm", false);
  lastFiredDay = prefs.getInt("fired", INT32_MIN);
  applyTimeZone();
}

static bool localNow(int& minute, int& wday, int32_t& day, struct tm* out = nullptr) {
  time_t t = time(nullptr);
  if (t < 1700000000) return false;  // clock not set yet
  struct tm lt;
  localtime_r(&t, &lt);
  minute = lt.tm_hour * 60 + lt.tm_min;
  wday = lt.tm_wday;
  day = shantyman::daysFromCivil(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);  // local day number
  if (out) *out = lt;
  return true;
}

static shantyman::Alarm current() {
  shantyman::Alarm a;
  a.enabled = state.alarmOn;
  a.minute = state.alarmMinute;
  a.days = state.alarmDays;
  return a;
}

static void fire() {
  if (state.power) return;  // already listening: leave it alone
  shantyman::Band band = static_cast<shantyman::Band>(state.alarmBand);
  if (state.alarmKhz) state.khz[state.alarmBand] = shantyman::clampToBand(band, state.alarmKhz);
  state.volume = state.alarmVolume;
  fx::startRamp((uint32_t)state.alarmRampSec * 1000);
  announce::Quiet q;  // the alarm comes up from silence: no announcements over it
  cmd::setPower(true);
  radio::selectBand(band);
  cmd::setSleep(60);
  touchState();
}

void loop(uint32_t now) {
  static uint32_t lastEval = 0;
  if (now - lastEval < 5000) return;
  lastEval = now;
  int m, wd;
  int32_t day;
  if (!localNow(m, wd, day)) return;
  if (shantyman::alarmDue(current(), m, wd, day, lastFiredDay)) {
    lastFiredDay = day;
    prefs.putInt("fired", day);  // survives a restart within the minute
    log_i("Alarm");
    fire();
  }
  static int lastMinute = -1;  // the app shows the local time and countdown
  if (m != lastMinute) {
    lastMinute = m;
    touchState(false);
  }
}

void addStatus(JsonObject o) {
  o["on"] = state.alarmOn;
  o["minute"] = state.alarmMinute;
  o["days"] = state.alarmDays;
  o["band"] = shantyman::bandInfo(static_cast<shantyman::Band>(state.alarmBand)).name;
  o["khz"] = state.alarmKhz;
  o["volume"] = state.alarmVolume;
  o["ramp"] = state.alarmRampSec;
  o["tz"] = state.tz;
  o["tzName"] = state.tzName;
  int m, wd;
  int32_t day;
  if (localNow(m, wd, day)) {
    o["localMinute"] = m;
    o["next"] = shantyman::minutesUntilAlarm(current(), m, wd);
  }
}

}  // namespace wake
