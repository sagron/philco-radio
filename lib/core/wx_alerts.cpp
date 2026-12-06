#include "wx_alerts.h"

#include <cctype>
#include <cstdio>
#include <cstring>

#include "calendar.h"

namespace shantyman {

static std::string lower(const std::string& s) {
  std::string o;
  for (char c : s) o += (char)tolower((unsigned char)c);
  return o;
}
static bool endsWith(const std::string& s, const char* tail) {
  size_t n = strlen(tail);
  return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

WxKind wxKind(const std::string& event) {
  std::string e = lower(event);
  while (!e.empty() && e.back() == ' ') e.pop_back();
  if (endsWith(e, " test") || e == "test" || e.find("practice/demo") != std::string::npos) return WxKind::Test;
  if (endsWith(e, "warning") || endsWith(e, "emergency")) return WxKind::Warning;
  if (endsWith(e, "watch")) return WxKind::Watch;
  if (endsWith(e, "advisory")) return WxKind::Advisory;
  if (endsWith(e, "statement") || endsWith(e, "outlook") || endsWith(e, "message")) return WxKind::Statement;
  return WxKind::Other;
}

const char* wxKindName(WxKind k) {
  static const char* const n[] = {"warning", "watch", "advisory", "statement", "other", "test"};
  return n[(int)k];
}

const std::vector<std::string>& lifeThreatening() {
  static const std::vector<std::string> l = {
      "Tornado Warning",       "Flash Flood Warning",   "Extreme Wind Warning", "Tsunami Warning",
      "Hurricane Warning",     "Storm Surge Warning",   "Earthquake Warning",   "Civil Danger Warning",
      "Evacuation Immediate",  "Shelter In Place Warning", "Nuclear Power Plant Warning",
      "Hazardous Materials Warning", "Dust Storm Warning",
  };
  return l;
}

WxRules defaultWxRules() {
  WxRules r;
  for (auto& e : lifeThreatening()) r.byEvent.push_back({e, WX_SHOW | WX_SOUND | WX_WAKE | WX_FLASH | WX_BREAK});
  return r;
}

uint8_t wxActions(const WxRules& r, const std::string& event) {
  std::string e = lower(event);
  WxKind k = wxKind(event);
  uint8_t always = k == WxKind::Test ? 0 : WX_SHOW;
  for (auto& x : r.byEvent)
    if (lower(x.event) == e) return x.acts | always;
  return r.byKind[(int)k] | always;
}

bool wxQuiet(const WxRules& r, int weekday, int minute) {
  if (!r.quietOn || r.quietStart == r.quietEnd) return false;
  weekday = ((weekday % 7) + 7) % 7;
  if (r.quietStart < r.quietEnd)  // same day, e.g. 13:00–15:00
    return (r.quietDays >> weekday & 1) && minute >= r.quietStart && minute < r.quietEnd;
  // Past midnight, e.g. 22:00–07:00: tonight's part belongs to today, the morning's to yesterday.
  if (minute >= r.quietStart) return r.quietDays >> weekday & 1;
  if (minute < r.quietEnd) return r.quietDays >> ((weekday + 6) % 7) & 1;
  return false;
}

WxDecision wxDecide(const WxRules& r, const std::string& event, bool radioOn, int weekday, int minute) {
  return wxDecideActs(r, wxActions(r, event), radioOn, weekday, minute);
}

WxDecision wxDecideActs(const WxRules& r, uint8_t a, bool radioOn, int weekday, int minute) {
  WxDecision d;
  d.show = a & WX_SHOW;
  if (!r.on) return d;
  d.flash = a & WX_FLASH;
  d.sound = a & (WX_SOUND | WX_WAKE);  // waking it means it's heard
  d.wake = (a & WX_WAKE) && !radioOn;
  bool hold = wxQuiet(r, weekday, minute) && !(a & WX_BREAK) && (!radioOn || r.quietWhenOn);
  if (hold) d.sound = d.wake = false;
  return d;
}

// Spoken clips: the common ones by name, the rest "Weather alert".
static const char* const CLIPS[][2] = {
    {"Tornado Warning", "wx-tornado-warning"},
    {"Tornado Watch", "wx-tornado-watch"},
    {"Severe Thunderstorm Warning", "wx-severe-thunderstorm-warning"},
    {"Severe Thunderstorm Watch", "wx-severe-thunderstorm-watch"},
    {"Flash Flood Warning", "wx-flash-flood-warning"},
    {"Flood Warning", "wx-flood-warning"},
    {"Extreme Wind Warning", "wx-extreme-wind-warning"},
    {"Hurricane Warning", "wx-hurricane-warning"},
    {"Tropical Storm Warning", "wx-tropical-storm-warning"},
    {"Winter Storm Warning", "wx-winter-storm-warning"},
    {"Blizzard Warning", "wx-blizzard-warning"},
    {"Ice Storm Warning", "wx-ice-storm-warning"},
    {"Excessive Heat Warning", "wx-heat-warning"},
    {"Extreme Heat Warning", "wx-heat-warning"},
    {"High Wind Warning", "wx-high-wind-warning"},
    {"Tsunami Warning", "wx-tsunami-warning"},
    {"Civil Danger Warning", "wx-civil-danger-warning"},
    {"Evacuation Immediate", "wx-evacuation"},
    {"Required Weekly Test", "wx-test"},
    {"Required Monthly Test", "wx-test"},
    {"National Periodic Test", "wx-test"},
    {"Practice/Demo Warning", "wx-test"},
};

const char* wxClip(const std::string& event) {
  std::string e = lower(event);
  for (auto& c : CLIPS)
    if (lower(c[0]) == e) return c[1];
  return "wx-alert";
}

const std::vector<const char*>& wxClipIds() {
  static std::vector<const char*> ids;
  if (ids.empty()) {
    ids.push_back("wx-alert");
    for (auto& c : CLIPS) {
      bool seen = false;
      for (auto id : ids) seen |= !strcmp(id, c[1]);
      if (!seen) ids.push_back(c[1]);
    }
  }
  return ids;
}

int64_t wxParseTime(const char* iso) {
  if (!iso) return 0;
  int y, mo, d, h, mi, s, n = 0;
  if (sscanf(iso, "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &s, &n) != 6) return 0;
  if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 60) return 0;
  const char* p = iso + n;
  if (*p == '.') while (*++p >= '0' && *p <= '9') {}  // fractions of a second
  int off = 0;
  if (*p == '+' || *p == '-') {
    int oh = 0, om = 0;
    if (sscanf(p + 1, "%2d:%2d", &oh, &om) < 1) return 0;
    off = (oh * 60 + om) * 60 * (*p == '-' ? -1 : 1);
  } else if (*p != 'Z' && *p) {
    return 0;
  }
  return (int64_t)daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s - off;
}

std::vector<std::string> wxSameCodes(const WxRules& r, const std::string& own) {
  std::vector<std::string> out;
  if (r.sameArea == 2) return out;
  if (r.sameArea == 1) {
    std::string cur;
    for (char c : r.sameCodes + ",") {
      if (c >= '0' && c <= '9') cur += c;
      else if (c == ',' || c == ' ' || c == ';') {
        if (cur.size() == 5) cur = "0" + cur;
        if (cur.size() == 6) out.push_back(cur);
        cur.clear();
      }
    }
    if (!out.empty()) return out;
  }
  if (own.size() == 6) out.push_back(own);
  return out;
}

bool sameIsTest(const char* code) {
  return code && (!strcmp(code, "RWT") || !strcmp(code, "RMT") || !strcmp(code, "DMO") || !strcmp(code, "NPT"));
}

const char* sameEvent(const char* code) {
  static const char* const map[][2] = {
      {"TOR", "Tornado Warning"},         {"TOA", "Tornado Watch"},
      {"SVR", "Severe Thunderstorm Warning"}, {"SVA", "Severe Thunderstorm Watch"},
      {"FFW", "Flash Flood Warning"},     {"FFA", "Flash Flood Watch"},
      {"FLW", "Flood Warning"},           {"FLA", "Flood Watch"},
      {"EWW", "Extreme Wind Warning"},    {"HUW", "Hurricane Warning"},
      {"HUA", "Hurricane Watch"},         {"TRW", "Tropical Storm Warning"},
      {"TRA", "Tropical Storm Watch"},    {"SSW", "Storm Surge Warning"},
      {"WSW", "Winter Storm Warning"},    {"WSA", "Winter Storm Watch"},
      {"BZW", "Blizzard Warning"},        {"HWW", "High Wind Warning"},
      {"TSW", "Tsunami Warning"},         {"TSA", "Tsunami Watch"},
      {"EQW", "Earthquake Warning"},      {"CDW", "Civil Danger Warning"},
      {"EVI", "Evacuation Immediate"},    {"SPW", "Shelter In Place Warning"},
      {"NUW", "Nuclear Power Plant Warning"}, {"HMW", "Hazardous Materials Warning"},
      {"DSW", "Dust Storm Warning"},      {"SVS", "Severe Weather Statement"},
      {"SPS", "Special Weather Statement"}, {"RWT", "Required Weekly Test"},
      {"RMT", "Required Monthly Test"},   {"EAN", "Emergency Action Notification"},
      {"NPT", "National Periodic Test"},  {"DMO", "Practice/Demo Warning"},
  };
  if (!code) return nullptr;
  for (auto& m : map)
    if (!strcmp(m[0], code)) return m[1];
  return nullptr;
}

}  // namespace shantyman
