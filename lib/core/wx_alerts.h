#pragma once
// Weather alerts: what the radio does about each one. Alerts come from the National Weather
// Service (wx_alerts.cpp on the radio fetches them for its own location); a weather-band receiver
// (an Si4707, later) would add alerts heard on air, named by their SAME event codes.
//
// Each alert type has actions, set per kind (warnings, watches, advisories, statements) with
// overrides per event ("Tornado Warning"): show it on the screens, sound it (tone + spoken
// alert), wake the radio (turn on and stay on), flash the lights, and break through quiet hours.
// Showing is always on. Pure C++, tested on a PC.
#include <stdint.h>

#include <string>
#include <vector>

namespace shantyman {

// Test is the weather radio's own tests (Required Weekly Test, Required Monthly Test, National
// Periodic Test, Practice/Demo Warning): like any other kind, but it can also be left off the screens.
enum class WxKind : uint8_t { Warning = 0, Watch, Advisory, Statement, Other, Test };
constexpr int WX_KINDS = 6;
WxKind wxKind(const std::string& event);  // by the last word: "… Warning", "… Watch", "… Test"…
const char* wxKindName(WxKind k);         // "warning", "watch", "advisory", "statement", "other", "test"

enum : uint8_t { WX_SHOW = 1, WX_SOUND = 2, WX_WAKE = 4, WX_FLASH = 8, WX_BREAK = 16 };

struct WxEventRule {
  std::string event;  // as the NWS names it: "Tornado Warning"
  uint8_t acts = 0;
};

struct WxRules {
  bool on = true;
  uint8_t byKind[WX_KINDS] = {WX_SHOW | WX_SOUND | WX_FLASH, WX_SHOW, WX_SHOW, WX_SHOW, WX_SHOW, 0};  // tests: only logged
  std::vector<WxEventRule> byEvent;  // overrides (case doesn't matter)
  // Quiet hours (local time): alerts that sound wait unless they break through. While the radio
  // is on someone's listening, so they sound anyway unless quietWhenOn.
  bool quietOn = true;
  uint16_t quietStart = 22 * 60, quietEnd = 7 * 60;  // minutes since midnight; may wrap past midnight
  uint8_t quietDays = 0x7F;                          // bit per weekday the quiet hours start on, bit 0 = Sunday
  bool quietWhenOn = false;
  // Alerts play at their own volume, whatever the listening volume or a profile's limit, and the
  // volume goes back afterwards. A woken radio plays the weather radio at it too.
  uint8_t volume = 50;
  uint8_t wakeMinutes = 15;  // a woken radio plays the weather radio this long, then turns off again
  // A weather-band receiver: what the station's 1050 Hz alert tone does (heard while the receiver
  // isn't busy with another band), and the channel (1..7; 0 = the clearest one here).
  uint8_t onAir = WX_SHOW | WX_SOUND | WX_WAKE | WX_FLASH | WX_BREAK;
  uint8_t wbChannel = 0;
  // With the second (watching) receiver the station's SAME data says what the alert is and where:
  // which areas count. 0 = the radio's own county (from its location), 1 = the counties listed in
  // sameCodes ("040109,040027"), 2 = anything the station sends.
  uint8_t sameArea = 0;
  std::string sameCodes;
  // Which weather receiver: 0 = automatic (the USB SDR when it's working, else the Si4743 chip),
  // 1 = the chip, 2 = the SDR.
  uint8_t receiver = 0;
};

// The defaults: warnings sound and flash; life-threatening warnings also wake the radio and break
// through quiet hours (lifeThreatening()).
WxRules defaultWxRules();
const std::vector<std::string>& lifeThreatening();
// An event's actions: its override, else its kind's. Always includes WX_SHOW, except for tests,
// which may be left off the screens (0: only logged).
uint8_t wxActions(const WxRules& r, const std::string& event);

// Is it quiet hours at this local weekday (0 = Sunday) and minute? Hours that wrap past midnight
// belong to the day they started.
bool wxQuiet(const WxRules& r, int weekday, int minute);

struct WxDecision {
  bool show = true, sound = false, wake = false, flash = false;
};
// What to do about a new alert now. Sound with the radio off powers it up just for the alert;
// wake turns it on and keeps it on. Quiet hours hold back sound and wake (not show or flash) unless
// the alert breaks through, and while the radio is on only if quietWhenOn.
WxDecision wxDecide(const WxRules& r, const std::string& event, bool radioOn, int weekday, int minute);
// The same for given actions (the on-air alert tone uses r.onAir).
WxDecision wxDecideActs(const WxRules& r, uint8_t acts, bool radioOn, int weekday, int minute);

// The spoken clip for an event ("wx-tornado-warning"), or the general one ("wx-alert").
const char* wxClip(const std::string& event);
const std::vector<const char*>& wxClipIds();  // every clip id, for the announcer list

// An NWS time ("2026-12-06T18:00:00-06:00", ISO 8601 with an offset) as Unix seconds; 0 if not one.
int64_t wxParseTime(const char* iso);

// The SAME county codes an on-air alert must cover (empty: any). `own` is the radio's own county
// ("040109"); not known yet, any alert counts (better one too many than a missed warning).
std::vector<std::string> wxSameCodes(const WxRules& r, const std::string& own);
// SAME tests and demonstrations (RWT, RMT, DMO, NPT); they act by the Test kind's settings.
bool sameIsTest(const char* code);

// SAME event codes (what a weather-band receiver decodes on air) as NWS event names:
// "TOR" → "Tornado Warning". nullptr if unknown.
const char* sameEvent(const char* code);

}  // namespace shantyman
