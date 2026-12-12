// Host-side unit tests for lib/core. Build and run: make -C test/host
#include "tuner_logic.h"
#include "ir_decode.h"
#include <algorithm>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "acme_logic.h"
#include "light_color.h"
#include "guest_codes.h"
#include "voice_logic.h"
#include "dial_map.h"
#include "eibi.h"
#include "extras.h"
#include "controls.h"
#include "power_seq.h"
#include "station_table.h"
#include "haptic.h"
#include "knob_map.h"
#include "knob_proto.h"
#include "local_fcc.h"
#include "light_fx.h"
#include "led_power.h"
#include "led_layout.h"
#include "location.h"
#include "music_vis.h"
#include "pack_logic.h"
#include "spoken_numbers.h"
#include "subnets.h"
#include "tap_hold.h"
#include "url_util.h"
#include "outage_logic.h"

using namespace shantyman;

static int failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
      failures++;                                                      \
    }                                                                  \
  } while (0)

static Station mk(Band b, uint32_t khz, const char* name, std::vector<TimeWindow> w = {}) {
  Station s;
  s.band = b;
  s.khz = khz;
  s.name = name;
  s.windows = std::move(w);
  return s;
}

static void testParse() {
  CHECK(parseHHMM("00:00") == 0);
  CHECK(parseHHMM("20:30") == 1230);
  CHECK(parseHHMM("24:00") == 0);
  CHECK(parseHHMM("7:05") == 425);
  CHECK(parseHHMM("25:00") == -1);
  CHECK(parseHHMM("12:60") == -1);
  CHECK(parseHHMM("1230") == -1);
  CHECK(parseHHMM("ab:cd") == -1);
  CHECK(parseHHMM("") == -1);
}

static void testWindows() {
  TimeWindow evening{1200, 1320};  // 20:00-22:00
  CHECK(evening.contains(1200));
  CHECK(evening.contains(1319));
  CHECK(!evening.contains(1320));
  TimeWindow overnight{1380, 120};  // 23:00-02:00
  CHECK(overnight.contains(1400));
  CHECK(overnight.contains(60));
  CHECK(!overnight.contains(600));
  TimeWindow allDay{0, 0};
  CHECK(allDay.contains(777));
}

static void testFind() {
  StationTable t;
  t.stations.push_back(mk(Band::FM, 101100, "Rock 101"));
  t.stations.push_back(mk(Band::FM, 101300, "News 101.3"));
  t.stations.push_back(mk(Band::AM, 1000, "AM 1000"));
  t.stations.push_back(mk(Band::SW, 9410, "BBC eve", {{1200, 1320}}));
  t.stations.push_back(mk(Band::SW, 9410, "Other morning", {{360, 480}}));

  // exact and within snap
  CHECK(t.find(Band::FM, 101100, -1) && t.find(Band::FM, 101100, -1)->name == "Rock 101");
  CHECK(t.find(Band::FM, 101200, -1) != nullptr);  // 100 kHz from both: first nearest wins
  CHECK(t.find(Band::FM, 101400, -1)->name == "News 101.3");
  CHECK(t.find(Band::FM, 101500, -1) == nullptr);  // outside snap
  // band isolation
  CHECK(t.find(Band::AM, 101100, -1) == nullptr);
  CHECK(t.find(Band::AM, 1004, -1)->name == "AM 1000");
  CHECK(t.find(Band::AM, 1006, -1) == nullptr);
  // time windows pick the scheduled broadcaster
  CHECK(t.find(Band::SW, 9410, 1250)->name == "BBC eve");
  CHECK(t.find(Band::SW, 9410, 400)->name == "Other morning");
  CHECK(t.find(Band::SW, 9410, 900) == nullptr);  // nothing scheduled
  CHECK(t.find(Band::SW, 9410, -1) != nullptr);   // unknown time: ignore windows
}

static void testNext() {
  StationTable t;
  t.stations.push_back(mk(Band::FM, 90100, "A"));
  t.stations.push_back(mk(Band::FM, 95500, "B"));
  t.stations.push_back(mk(Band::FM, 104300, "C"));
  t.stations.push_back(mk(Band::AM, 700, "X"));
  CHECK(t.next(Band::FM, 90100, -1, +1)->name == "B");
  CHECK(t.next(Band::FM, 95500, -1, +1)->name == "C");
  CHECK(t.next(Band::FM, 104300, -1, +1)->name == "A");  // wraps
  CHECK(t.next(Band::FM, 90100, -1, -1)->name == "C");   // wraps backwards
  CHECK(t.next(Band::FM, 100000, -1, -1)->name == "B");
  CHECK(t.next(Band::SW, 10000, -1, +1) == nullptr);     // empty band
  CHECK(t.countOnBand(Band::FM) == 3);
}

static void testDialMap() {
  DialMap m = DialMap::defaults(6000);
  CHECK(m.khzToSteps(Band::AM, 550) == 300);
  CHECK(m.khzToSteps(Band::AM, 1700) == 5700);
  CHECK(m.khzToSteps(Band::AM, 400) == 300);    // clamps
  CHECK(m.khzToSteps(Band::AM, 9999) == 5700);  // clamps
  long mid = m.khzToSteps(Band::FM, 98000);
  CHECK(mid == 3000);
  CHECK(m.stepsToKhz(Band::FM, 3000) == 98000);
  // non-linear calibration round-trips
  m.setPoints(Band::AM, {{1700, 5600}, {550, 250}, {1000, 3300}});
  CHECK(m.khzToSteps(Band::AM, 1000) == 3300);
  CHECK(m.khzToSteps(Band::AM, 775) == 1775);
  for (uint32_t f = 550; f <= 1700; f += 10) {
    uint32_t back = m.stepsToKhz(Band::AM, m.khzToSteps(Band::AM, f));
    CHECK(back + 1 >= f && back <= f + 1);
  }
  // saved tables are checked before use; two points at one position don't divide by zero
  CHECK(DialMap::validPoints({{1700, 5600}, {550, 250}, {1000, 3300}}, 6000));
  CHECK(!DialMap::validPoints({{550, 250}}, 6000));                         // one point
  CHECK(!DialMap::validPoints({{550, 250}, {1000, 250}}, 6000));            // steps not rising
  CHECK(!DialMap::validPoints({{550, 3000}, {1000, 250}}, 6000));           // steps falling
  CHECK(!DialMap::validPoints({{550, 250}, {550, 900}}, 6000));             // same kHz twice
  CHECK(!DialMap::validPoints({{550, -5}, {1000, 900}}, 6000));             // off the dial
  CHECK(!DialMap::validPoints({{550, 250}, {1000, 9000}}, 6000));           // past the travel
  m.setPoints(Band::AM, {{550, 1000}, {1000, 1000}, {1700, 5000}});
  CHECK(m.stepsToKhz(Band::AM, 1000) == 550);
}

static void testTapHold() {
  TapHold b(1500, 10000, 25);
  uint32_t t = 0;
  // bounce then a short press = one tap
  CHECK(b.update(true, t) == ButtonEvent::None);
  CHECK(b.update(false, t += 5) == ButtonEvent::None);
  CHECK(b.update(true, t += 5) == ButtonEvent::None);
  CHECK(b.update(true, t += 30) == ButtonEvent::None);  // now stable down
  CHECK(b.update(false, t += 200) == ButtonEvent::None);
  CHECK(b.update(false, t += 30) == ButtonEvent::Tap);
  CHECK(b.update(false, t += 30) == ButtonEvent::None);

  // long press: Hold at 1.5 s, Hold2 at 10 s, no tap on release
  CHECK(b.update(true, t += 1000) == ButtonEvent::None);
  CHECK(b.update(true, t += 30) == ButtonEvent::None);
  uint32_t down = t;
  CHECK(b.update(true, down + 1400) == ButtonEvent::None);
  CHECK(b.update(true, down + 1500) == ButtonEvent::Hold);
  CHECK(b.update(true, down + 1600) == ButtonEvent::None);
  CHECK(b.update(true, down + 10000) == ButtonEvent::Hold2);
  CHECK(b.update(true, down + 11000) == ButtonEvent::None);
  t = down + 11000;
  CHECK(b.update(false, t += 1) == ButtonEvent::None);
  CHECK(b.update(false, t += 30) == ButtonEvent::None);  // release after hold: no tap

  // millis() wrap-around
  TapHold w(1500, 0, 25);
  uint32_t near = 0xFFFFFF00u;
  w.update(true, near);
  w.update(true, near + 30);
  CHECK(w.update(true, near + 30 + 1500) == ButtonEvent::Hold);
}

// Power-outage mode (lib/core/outage_logic.h).
static void testOutage() {
  // Mains: out after 2 s low, back after 10 s high; a short dip or a short return doesn't count.
  MainsWatch m;
  m.reset(true);
  CHECK(!m.out());
  CHECK(!m.update(false, 1000) && !m.update(false, 2500));  // low for 1.5 s
  CHECK(!m.update(true, 2600) && !m.out());                 // back before 2 s: still in
  CHECK(!m.update(false, 5000) && !m.update(false, 6999) && m.update(false, 7000) && m.out());
  CHECK(!m.update(true, 8000) && !m.update(true, 17999) && !m.update(false, 18000));  // high 10 s less a ms, then a dip
  CHECK(m.out());
  CHECK(!m.update(true, 20000) && m.update(true, 30000) && !m.out());
  m.reset(false);
  CHECK(m.out());  // started on battery: out at once

  // The meter: 6 W for an hour on battery uses 6 Wh of 40; the minutes left follow the average.
  BatteryMeter b;
  b.setUsableWh(40);
  CHECK(b.minutesLeft() == -1 && std::fabs(b.fractionLeft() - 1) < 1e-6);
  for (int i = 0; i < 3600; i++) b.add(6.0f, 1000, true);
  CHECK(std::fabs(b.usedWh() - 6.0f) < 0.05f);
  CHECK(std::fabs(b.averageW() - 6.0f) < 0.01f);
  CHECK(std::abs(b.minutesLeft() - 340) <= 2);  // 34 Wh at 6 W
  CHECK(std::fabs(b.fractionLeft() - 0.85f) < 0.01f);
  b.add(NAN, 1000, true);
  b.add(-1, 1000, true);
  b.add(5000, 1000, true);
  CHECK(std::fabs(b.usedWh() - 6.0f) < 0.05f);  // nonsense readings count for nothing
  b.add(6.0f, 3600000, true);                     // a stalled loop counts a minute at most
  CHECK(std::fabs(b.usedWh() - 6.1f) < 0.05f);
  for (int i = 0; i < 60; i++) b.add(3.0f, 60000, false);  // an hour on mains: refills 8 Wh (to empty)
  CHECK(b.usedWh() == 0 && b.fractionLeft() == 1);
  b.setUsedWh(100);
  CHECK(b.usedWh() == 40 && b.fractionLeft() == 0 && b.minutesLeft() == 0);
  for (int i = 0; i < 100; i++) b.add(6.0f, 60000, true);
  CHECK(b.usedWh() == 40);  // never past empty

  // Step-down by what's left.
  CHECK(lightStep(1.0f) == LightStep::Full && lightStep(0.51f) == LightStep::Full);
  CHECK(lightStep(0.5f) == LightStep::Half && lightStep(0.26f) == LightStep::Half);
  CHECK(lightStep(0.25f) == LightStep::Night && lightStep(0.11f) == LightStep::Night);
  CHECK(lightStep(0.1f) == LightStep::Off && lightStep(0) == LightStep::Off);

  OutageScene sc = outageScene(0.2f, true, LightStep::Full);
  CHECK(std::fabs(sc.back - 0.2f) < 1e-6 && std::fabs(sc.dial - 0.05f) < 1e-6);
  sc = outageScene(0.2f, true, LightStep::Half);
  CHECK(std::fabs(sc.back - 0.1f) < 1e-6 && std::fabs(sc.dial - 0.05f) < 1e-6);
  sc = outageScene(0.2f, true, LightStep::Night);
  CHECK(sc.back == 0 && std::fabs(sc.dial - 0.025f) < 1e-6);
  sc = outageScene(0.2f, true, LightStep::Off);
  CHECK(sc.back == 0 && sc.dial == 0);
  sc = outageScene(0.2f, false, LightStep::Full);
  CHECK(sc.back == 0 && sc.dial == 0);
  sc = outageScene(0.04f, true, LightStep::Night);
  CHECK(std::fabs(sc.dial - 0.02f) < 1e-6);  // never below a glimmer

  // The sun over Chicago: midday at the solstices, after sunset in December, late night in June.
  CHECK(std::fabs(sunElevation(41.88, -87.63, 1797876000) - 24.7) < 1.0);  // 2026-12-21 12:00 CST
  CHECK(std::fabs(sunElevation(41.88, -87.63, 1782064800) - 71.6) < 1.0);  // 2026-06-21 13:00 CDT
  CHECK(afterDark(41.88, -87.63, 1797894000));                              // 17:00 CST, sunset 16:23
  CHECK(afterDark(41.88, -87.63, 1782100800));                              // 23:00 CDT
  CHECK(!afterDark(41.88, -87.63, 1797876000));
  // The south and east: Sydney at its midsummer solar noon (2026-12-21 13:00 AEDT): 90 - 33.9 + 23.4.
  CHECK(std::fabs(sunElevation(-33.87, 151.21, 1797818400) - 79.6) < 1.0);
  CHECK(!afterDark(-33.87, 151.21, 1797811200 + 8 * 3600) && afterDark(-33.87, 151.21, 1797811200 + 10 * 3600));  // sunset 20:05 AEDT

  // Cues.
  CHECK(lowBatteryBreath(0) == 0 && lowBatteryBreath(1500) > 0.99f && lowBatteryBreath(3000) == 0);
  CHECK(lowBatteryBreath(61500) > 0.99f && lowBatteryBreath(30000) == 0);
  CHECK(locatorBlink(0) && locatorBlink(10100) && !locatorBlink(10200) && !locatorBlink(5000));
}

static void testPower() {
  PowerSequencer p(2500, 30 * 60 * 1000);
  PowerOutputs o = p.update(0, false, true);
  CHECK(!o.outlet && !o.subRelay && !o.audioOn);

  p.requestOn(1000);
  o = p.update(1000, false, true);
  CHECK(o.outlet && !o.subRelay && !o.audioOn);  // Fosi settling
  o = p.update(3499, false, true);
  CHECK(o.outlet && !o.subRelay);
  o = p.update(3500, false, true);
  CHECK(o.outlet && o.subRelay && o.audioOn);
  o = p.update(4000, false, false);  // profile turns the sub off
  CHECK(o.outlet && !o.subRelay && o.audioOn);

  // off while turntable is spinning: audio+sub off now, outlet stays on
  p.requestOff(5000);
  o = p.update(5000, true, true);
  CHECK(o.outlet && !o.subRelay && !o.audioOn);
  o = p.update(60000, true, true);
  CHECK(o.outlet);
  o = p.update(61000, false, true);  // platter stopped
  CHECK(!o.outlet && p.state() == PowerState::Off);

  // timeout if the platter never stops
  p.requestOn(100000);
  p.update(103000, false, true);
  p.requestOff(104000);
  o = p.update(104000 + 30 * 60 * 1000, true, true);
  CHECK(!o.outlet);

  // turning back on while waiting for the turntable skips the settle delay
  p.requestOn(200000);
  p.update(203000, false, true);
  p.requestOff(204000);
  p.update(204001, true, true);
  p.requestOn(205000);
  o = p.update(205000, true, true);
  CHECK(o.outlet && o.subRelay && o.audioOn);
}

static void testUrl() {
  CHECK(urlEncode("http://a.b/c?x=1&y=2") == "http%3A%2F%2Fa.b%2Fc%3Fx%3D1%26y%3D2");
  CHECK(urlEncode("abc-_.~") == "abc-_.~");
  CHECK(hexDecode("48656C6C6F") == "Hello");
  CHECK(hexDecode("zz") == "zz");
  CHECK(hexDecode("abc") == "abc");
}

static void testEibi() {
  // 2026: last Sunday of March = 29th, of October = 25th
  CHECK(dayOfWeek(2026, 11, 27) == 5);  // Friday
  CHECK(lastSunday(2026, 3) == 29);
  CHECK(lastSunday(2026, 10) == 25);
  CHECK(lastSunday(2024, 2) == 25);      // leap year
  CHECK(eibiSeason(2026, 11, 27) == "b26");
  CHECK(eibiSeason(2026, 10, 24) == "a26");
  CHECK(eibiSeason(2026, 10, 25) == "b26");
  CHECK(eibiSeason(2027, 1, 15) == "b26");
  CHECK(eibiSeason(2027, 3, 27) == "b26");
  CHECK(eibiSeason(2027, 3, 28) == "a27");  // last Sunday of March 2027
  CHECK(eibiSeason(2000, 1, 1) == "b99");
  CHECK(eibiFileName("b26") == "sked-b26.csv");

  EibiRow r;
  CHECK(!parseEibiLine("kHz:75;Time(UTC):93;Days:59;ITU:49;Station:201;Lng:49;Target:62;Remarks:135;P:35;Start:60;Stop:60", r));
  CHECK(parseEibiLine("9410;1800-1900;;G;BBC World Service;E;EAf;sm;1;;", r));
  CHECK(r.khz == 9410 && r.startMin == 1080 && r.endMin == 1140 && r.station == "BBC World Service" && r.lang == "E");
  CHECK(parseEibiLine("15140.0;0000-2400;Mo-Fr;NZL;RNZ Pacific;E;Pac;;1;;", r));
  CHECK(r.khz == 15140 && r.startMin == 0 && r.endMin == 1440 && r.days == "Mo-Fr");
  CHECK(parseEibiLine(" 11780 ; 2300-0100 ;;B;Example ; F ;Am", r) && r.station == "Example" && r.lang == "F");
  CHECK(!parseEibiLine("9410;1800-19;;G;X;E;EAf", r));     // bad time
  CHECK(!parseEibiLine("9410;1800-1900;;G;;E;EAf", r));    // no station
  CHECK(!parseEibiLine("", r));
  CHECK(parseEibiLine("6090;0000-0100;;LUX;R. T\xe9l\xe9;F;Eu", r) && r.station == "R. T\xc3\xa9l\xc3\xa9");

  EibiCollector col({{"BBC World Service", "E"}, {"RNZ Pacific", ""}, {"Gone", "E"}}, 2300, 26100, "b26");
  col.feed("kHz:75;Time(UTC):93;Days:59;ITU:49;Station:201;Lng:49;Target:62");
  col.feed("9410;1800-1900;;G;BBC World Service;E;EAf");
  col.feed("9410;1800-1900;;G;BBC World Service;E;WAf");   // same slot, other target: once
  col.feed("5875;0300-0400;;G;BBC World Service;E;EAf");
  col.feed("7445;0300-0400;;G;BBC World Service;Ha;WAf");  // other language
  col.feed("198;0000-2400;;G;BBC World Service;E;UK");     // LW, below the dial range
  col.feed("15720;0000-2400;;NZL;RNZ Pacific;Bi;Pac");
  CHECK(col.validLines() == 6);
  CHECK(col.rows(0).size() == 2 && col.rows(0)[1].khz == 5875);
  CHECK(col.rows(1).size() == 1 && col.rows(1)[0].lang == "Bi");
  CHECK(col.rows(2).empty());
  CHECK(formatHHMM(0) == "00:00" && formatHHMM(1440) == "24:00" && formatHHMM(605) == "10:05");
}

static int32_t D(int y, int m, int d) { return daysFromCivil(y, m, d); }

static void testCalendar() {
  CHECK(D(1970, 1, 1) == 0 && D(2026, 11, 27) == 20784);
  CHECK(weekdayOf(D(2026, 11, 27)) == 5 && weekdayOf(D(1970, 1, 1)) == 4 && weekdayOf(D(1969, 12, 28)) == 0);
  bool rt = true;
  for (int32_t z = D(1999, 1, 1); z < D(2032, 1, 1); z++) {
    int y, m, d;
    civilFromDays(z, y, m, d);
    rt &= D(y, m, d) == z && weekdayOf(z) == dayOfWeek(y, m, d);
  }
  CHECK(rt);
  CHECK(parseIsoDate("2027-02-28") == D(2027, 2, 28) && parseIsoDate("2027-02-29") == NO_DAY && parseIsoDate("x") == NO_DAY);
  CHECK(formatIsoDate(D(2026, 11, 1)) == "2026-11-01");

  // Tabular Islamic calendar. Announced starts of Ramadan: 1447 = 18/19 Feb 2026,
  // 1448 = about 8 Feb 2027. Tabular dates may be a day off; check within one day.
  auto ramadanStart = [](int32_t from) {
    for (int32_t z = from; z < from + 400; z++) {
      int y, m, d;
      islamicFromDays(z, y, m, d);
      if (m == 9 && d == 1) return z;
    }
    return NO_DAY;
  };
  int32_t r1447 = ramadanStart(D(2026, 1, 1)), r1448 = ramadanStart(D(2027, 1, 1));
  CHECK(r1447 >= D(2026, 2, 17) && r1447 <= D(2026, 2, 20));
  CHECK(r1448 >= D(2027, 2, 6) && r1448 <= D(2027, 2, 9));
  int y, m, d;
  islamicFromDays(D(2026, 11, 27), y, m, d);
  CHECK(y == 1448 && m == 6);  // Jumada al-Akhirah 1448
  bool cont = true;            // day-by-day continuity: d increments or month rolls over
  int py, pm, pd;
  islamicFromDays(D(2020, 1, 1), py, pm, pd);
  for (int32_t z = D(2020, 1, 2); z < D(2040, 1, 1); z++) {
    islamicFromDays(z, y, m, d);
    bool ok = (y == py && m == pm && d == pd + 1) || (d == 1 && ((m == pm + 1 && y == py) || (m == 1 && pm == 12 && y == py + 1)));
    ok &= pd >= 29 || !(d == 1);
    cont &= ok;
    py = y, pm = m, pd = d;
  }
  CHECK(cont);
}

static void testDaySpec() {
  auto on = [](const char* spec, int y, int m, int d) { return parseDaySpec(spec).matches(D(y, m, d)); };
  // Fri 27 Nov 2026; Sat 28; Sun 29; Mon 30
  CHECK(parseDaySpec("").kind == DaySpec::Daily && on("", 2026, 11, 27));
  CHECK(on("Mo-Fr", 2026, 11, 27) && !on("Mo-Fr", 2026, 11, 28));
  CHECK(on("Sa,Su", 2026, 11, 29) && on("SaSu", 2026, 11, 28) && on("Sa/Su", 2026, 11, 28) && !on("SaSu", 2026, 11, 27));
  CHECK(on("MoWeFr", 2026, 11, 27) && !on("MoWeFr", 2026, 11, 28));
  CHECK(on("Fr-Mo", 2026, 11, 30) && on("We-Mo", 2026, 11, 29) && !on("Fr-Mo", 2026, 12, 1));
  CHECK(on("Tu,Th", 2026, 12, 1) && !on("Tu,Th", 2026, 12, 2));
  CHECK(on("1245", 2026, 11, 27) && !on("1245", 2026, 12, 2));  // Fr yes, We no
  CHECK(on("67", 2026, 11, 29) && on("7", 2026, 11, 29) && !on("7", 2026, 11, 28));
  CHECK(on("1-5", 2026, 11, 30) && !on("1-5", 2026, 11, 28));
  CHECK(on("mon-fri", 2026, 11, 30) && on("Saturday", 2026, 11, 28));
  // n-th / last weekday of the month
  CHECK(on("1.Sa", 2026, 11, 7) && !on("1.Sa", 2026, 11, 14) && !on("1.Sa", 2026, 11, 6));
  CHECK(on("3.Mo", 2026, 11, 16) && !on("3.Mo", 2026, 11, 23));
  CHECK(on("5.Mo", 2026, 11, 30) && on("Last1", 2026, 11, 30) && !on("Last1", 2026, 11, 23));
  CHECK(on("Last7", 2026, 11, 29) && on("LastSu", 2026, 11, 29) && !on("Last7", 2026, 11, 22));
  // a single date
  CHECK(on("15Sep", 2027, 9, 15) && !on("15Sep", 2027, 9, 16) && on("24dec", 2026, 12, 24));
  // Ramadan 1448 (tabular) and Haj 1447: 8-13 Dhu al-Hijjah ~ 25-30 May 2026
  CHECK(on("Ram", 2027, 2, 20) && !on("Ram", 2026, 11, 27) && !on("Ram", 2027, 4, 1));
  CHECK(on("Haj", 2026, 5, 27) && !on("Haj", 2026, 6, 10));
  // never / irregular
  CHECK(parseDaySpec("alt").kind == DaySpec::Never && parseDaySpec("altFr").kind == DaySpec::Never);
  CHECK(parseDaySpec("harm").kind == DaySpec::Never && parseDaySpec("spur").kind == DaySpec::Never && parseDaySpec("RSHD").kind == DaySpec::Never);
  CHECK(parseDaySpec("irr").kind == DaySpec::Irregular && on("irr", 2026, 11, 27) && on("test", 2026, 11, 27));
  CHECK(parseDaySpec("Mox").kind == DaySpec::Irregular);

  // Windows: days and dates apply to the UTC day the slot starts.
  TimeWindow sat{1380, 60, parseDaySpec("Sa")};  // Sa 23:00-01:00
  CHECK(sat.contains(1400, D(2026, 11, 28)));    // Sat 23:20
  CHECK(sat.contains(30, D(2026, 11, 29)));      // Sun 00:30: continuation
  CHECK(!sat.contains(30, D(2026, 11, 28)));     // Sat 00:30 = Friday's slot
  CHECK(!sat.contains(1400, D(2026, 11, 29)));
  CHECK(sat.contains(30));                       // date unknown: time only
  TimeWindow allSun{0, 0, parseDaySpec("Su")};   // 0000-2400 Sundays
  CHECK(allSun.contains(700, D(2026, 11, 29)) && !allSun.contains(700, D(2026, 11, 30)));
  TimeWindow nye{2300, 100, parseDaySpec("31Dec")};
  nye.startMin = 1380;
  nye.endMin = 60;
  CHECK(nye.contains(30, D(2027, 1, 1)) && !nye.contains(30, D(2026, 12, 31)) && nye.contains(1390, D(2026, 12, 31)));
  TimeWindow dated{600, 700};
  dated.dateFrom = D(2026, 11, 1);
  dated.dateTo = D(2027, 2, 28);
  CHECK(dated.contains(650, D(2026, 11, 1)) && dated.contains(650, D(2027, 2, 28)));
  CHECK(!dated.contains(650, D(2026, 10, 31)) && !dated.contains(650, D(2027, 3, 1)));
  TimeWindow never{600, 700, parseDaySpec("alt")};
  CHECK(!never.contains(650) && !never.contains(650, D(2026, 11, 27)));

  StationTable t;
  Station a; a.band = Band::SW; a.khz = 9410; a.name = "Weekday"; a.windows.push_back({1080, 1140, parseDaySpec("Mo-Fr")});
  Station b; b.band = Band::SW; b.khz = 9410; b.name = "Weekend"; b.windows.push_back({1080, 1140, parseDaySpec("SaSu")});
  t.stations = {a, b};
  CHECK(t.find(Band::SW, 9410, 1100, D(2026, 11, 25))->name == "Weekday");
  CHECK(t.find(Band::SW, 9410, 1100, D(2026, 11, 29))->name == "Weekend");
  CHECK(t.next(Band::SW, 9000, 1100, +1, D(2026, 11, 28))->name == "Weekend");
}

static void testEibiDates() {
  // B26: 25 Oct 2026 .. 27 Mar 2027; A27 from 28 Mar 2027; A26 29 Mar .. 24 Oct 2026
  CHECK(seasonFirstDay("b26") == D(2026, 10, 25) && seasonLastDay("b26") == D(2027, 3, 27));
  CHECK(seasonFirstDay("a26") == D(2026, 3, 29) && seasonLastDay("a26") == D(2026, 10, 24));
  CHECK(seasonFirstDay("a27") == D(2027, 3, 28));

  EibiRow r;
  auto res = [&](const char* start, const char* stop, int p, const char* season) {
    r.startDate = start;
    r.stopDate = stop;
    r.persistence = p;
    resolveEibiDates(r, season);
  };
  res("", "", 1, "b26");
  CHECK(r.dateFrom == NO_DAY && r.dateTo == NO_DAY);
  res("0111", "2802", 1, "b26");  // Nov-Feb window
  CHECK(r.dateFrom == D(2026, 11, 1) && r.dateTo == D(2027, 2, 28));
  res("0111", "2802", 1, "b27");  // 2028 is a leap year: Feb ends on the 29th
  CHECK(r.dateFrom == D(2027, 11, 1) && r.dateTo == D(2028, 2, 29));
  res("0103", "3103", 1, "b26");  // March window, "3103" is a month end, not the season end
  CHECK(r.dateFrom == D(2027, 3, 1) && r.dateTo == D(2027, 3, 31));
  res("0101", "2803", 1, "b26");  // stop = season end: the start is only when it began
  CHECK(r.dateFrom == NO_DAY && r.dateTo == D(2027, 3, 28));
  res("0101", "", 1, "b26");      // start alone on a lasting entry: began then, ignore
  CHECK(r.dateFrom == NO_DAY && r.dateTo == NO_DAY);
  res("1512", "", 6, "b26");      // P=6: from 15 Dec
  CHECK(r.dateFrom == D(2026, 12, 15) && r.dateTo == NO_DAY);
  res("", "1501", 1, "b26");      // ends 15 Jan 2027
  CHECK(r.dateTo == D(2027, 1, 15));
  res("", "2010[1121]", 1, "b26");  // with a last-heard note
  CHECK(r.dateTo == D(2026, 10, 20));
  res("2412", "2612", 6, "b26");  // Christmas specials
  CHECK(r.dateFrom == D(2026, 12, 24) && r.dateTo == D(2026, 12, 26));
  res("0107", "3110", 1, "a26");
  CHECK(r.dateFrom == D(2026, 7, 1) && r.dateTo == D(2026, 10, 31));
  res("1512", "1501", 1, "a26");  // wraps New Year in a summer season: before it, never on
  CHECK(r.dateFrom < r.dateTo && r.dateTo < seasonFirstDay("a26"));
  res("xx", "99", 1, "b26");
  CHECK(r.dateFrom == NO_DAY && r.dateTo == NO_DAY);

  // persistence
  EibiRow p;
  CHECK(parseEibiLine("9410;1800-1900;;G;X;E;Af;;8;;", p) && !eibiRowActive(p, "b26"));
  CHECK(parseEibiLine("9410;1800-1900;;G;X;E;Af;;4;;", p) && eibiRowActive(p, "b26") && !eibiRowActive(p, "a27"));
  CHECK(parseEibiLine("9410;1800-1900;;G;X;E;Af;;5;;", p) && !eibiRowActive(p, "b26") && eibiRowActive(p, "a27"));
  CHECK(parseEibiLine("9410;1800-1900;;G;X;E;Af;;98;;", p) && !eibiRowActive(p, "b26"));
  CHECK(parseEibiLine("9410;1800-1900;alt;G;X;E;Af;;1;;", p) && !eibiRowActive(p, "b26"));
  CHECK(parseEibiLine("9410;1800-1900;Ram;G;X;E;Af;;1;;", p) && eibiRowActive(p, "b26"));
  CHECK(parseEibiLine("9410;1800-1900;;G;X;E;Af;;6;2412;2612", p) && p.persistence == 6 && p.startDate == "2412" && p.stopDate == "2612");

  // Collector: filters and resolves; same time, different days or dates are separate slots
  EibiCollector col({{"X", ""}}, 2300, 26100, "b26");
  col.feed("9410;1800-1900;Mo-Fr;G;X;E;Af;;1;;");
  col.feed("9410;1800-1900;Mo-Fr;G;X;E;WAf;;1;;");    // same slot, other target: once
  col.feed("9410;1800-1900;Sa,Su;G;X;E;Af;;1;;");
  col.feed("9410;1800-1900;;G;X;E;Af;;6;2412;2612");
  col.feed("9410;1800-1900;;G;X;E;Af;;8;;");          // inactive
  col.feed("9415;1800-1900;alt;G;X;E;Af;;1;;");       // alternative frequency
  col.feed("9420;1800-1900;;G;X;E;Af;;5;;");          // summer only
  CHECK(col.rows(0).size() == 3);
  CHECK(col.rows(0)[2].dateFrom == D(2026, 12, 24) && col.rows(0)[2].dateTo == D(2026, 12, 26));
}

static void testFeatures() {
  CHECK(versionNewer("v0.2.0", "v0.1.9") && versionNewer("v0.1.10", "v0.1.9") && versionNewer("v1.0.0", "v0.9.9"));
  CHECK(!versionNewer("v0.1.0", "v0.1.0") && !versionNewer("v0.1.0", "v0.2.0") && !versionNewer("v0.2", "v0.2.0"));
  CHECK(versionNewer("v0.1.0", "dev") && versionNewer("v0.1.0", "dev-1a2b3c4") && !versionNewer("dev", "v0.1.0"));
  CHECK(!versionNewer("nightly", "v0.1.0") && versionNewer("v0.3.0", "v0.2.0-rc1"));
  CHECK(!versionNewer("v88888888888888888888.0.0", "v0.1.0") && versionNewer("v999999999.0.0", "v0.1.0"));
  CHECK(devBuild("dev.57") == 57 && devBuild("dev.57+1a2b3c4") == 57 && devBuild("dev-1a2b3c4") == -1);
  CHECK(devBuild("v0.2.0") == -1 && devBuild("dev.") == -1 && devBuild("dev.5x") == -1 && devBuild("dev.1234567890") == -1);
  {
    auto o = [](const char* l, const char* r, UpdateChannel c) { UpdateOffer x = updateOffer(l, r, c); return (x.offered ? 1 : 0) + (x.automatic ? 2 : 0); };
    const auto D = UpdateChannel::Dev, S = UpdateChannel::Stable;
    CHECK(o("dev.58", "dev.57", D) == 3 && o("dev.58", "dev.57+abc", D) == 3);  // newer development build: offered, automatic
    CHECK(o("dev.57", "dev.57+abc", D) == 0 && o("dev.56", "dev.57", D) == 0);  // same or older: nothing
    CHECK(o("dev.58", "v0.1.0", D) == 1 && o("dev.58", "dev-1a2b3c4", D) == 1);  // switching channel: a tap
    CHECK(o("v0.1.0", "dev.57", D) == 0);  // the development channel offers only development builds
    CHECK(o("v0.2.0", "v0.1.0", S) == 3 && o("v0.1.0", "v0.1.0", S) == 0 && o("v0.1.0", "v0.2.0", S) == 0);
    CHECK(o("v0.1.0", "dev.57", S) == 1 && o("v0.1.0", "dev-1a2b3c4", S) == 1);  // back to stable: a tap, never by itself
    CHECK(o("dev.58", "v0.1.0", S) == 0 && o("nightly", "v0.1.0", S) == 0);
  }

  CHECK(isStreamContentType("audio/mpeg") && isStreamContentType("audio/aacp") && isStreamContentType("Audio/MPEG; charset=x"));
  CHECK(isStreamContentType("application/vnd.apple.mpegurl") && isStreamContentType("application/ogg") && isStreamContentType("audio/x-scpls"));
  CHECK(!isStreamContentType("text/html") && !isStreamContentType("") && !isStreamContentType("application/json"));

  CHECK(staticGain(-1, 50) == STATIC_GAIN_FAR);
  CHECK(staticGain(30, 50) == STATIC_GAIN_NEAR && staticGain(50, 50) == STATIC_GAIN_NEAR);
  CHECK(staticGain(200, 50) == STATIC_GAIN_FAR && staticGain(500, 50) == STATIC_GAIN_FAR);
  float mid = staticGain(125, 50);
  CHECK(mid > STATIC_GAIN_NEAR && mid < STATIC_GAIN_FAR);
  CHECK(staticGain(100, 50) < staticGain(150, 50));  // gets louder moving away

  CHECK(easeRamp(0, 1000) == 0.0f && easeRamp(1000, 1000) == 1.0f && easeRamp(5000, 1000) == 1.0f && easeRamp(10, 0) == 1.0f);
  CHECK(easeRamp(500, 1000) > 0.49f && easeRamp(500, 1000) < 0.51f && easeRamp(250, 1000) < 0.25f);

  Alarm a;
  a.enabled = true;
  a.minute = 7 * 60 + 30;  // 07:30 Mon-Fri
  CHECK(alarmDue(a, 450, 1, 100, 99) && alarmDue(a, 452, 1, 100, 99) && !alarmDue(a, 453, 1, 100, 99));
  CHECK(!alarmDue(a, 449, 1, 100, 99) && !alarmDue(a, 450, 1, 100, 100));  // early / already fired today
  CHECK(!alarmDue(a, 450, 6, 100, 99) && !alarmDue(a, 450, 0, 100, 99));   // weekend
  a.enabled = false;
  CHECK(!alarmDue(a, 450, 1, 100, 99) && minutesUntilAlarm(a, 0, 1) == -1);
  a.enabled = true;
  CHECK(minutesUntilAlarm(a, 7 * 60, 1) == 30);                 // Mon 07:00 -> 30 min
  CHECK(minutesUntilAlarm(a, 8 * 60, 1) == 1440 - 30);          // Mon 08:00 -> Tue 07:30
  CHECK(minutesUntilAlarm(a, 8 * 60, 5) == 2 * 1440 + 1440 - 30);  // Fri 08:00 -> Mon 07:30
  a.days = 1 << 3;                                              // Wednesdays only
  CHECK(minutesUntilAlarm(a, 450, 3) == 7 * 1440);              // exactly now -> next week
  a.days = 0;
  CHECK(minutesUntilAlarm(a, 0, 1) == -1);
}

static void testControls() {
  ControlMap m = defaultControls();
  CHECK(m.keyCount == 6 && m.keyTap[0].action == Action::Power && m.keyHold[0].action == Action::Restart);
  CHECK(m.keyTap[5].action == Action::Bluetooth && m.keyHold[5].action == Action::Pair);
  CHECK(m.keyTap[1].action == Action::BandAM && m.keyHold[4].action == Action::Music);
  CHECK(m.knob[0].turn == KnobTurn::Volume && m.knob[1].heldTurn == HeldTurn::Profile && m.knob[3].tap.action == Action::NextStation);
  CHECK(m.drawerOpensPhono);

  Binding b;
  CHECK(parseBinding("amfm", b) && b.action == Action::FlipAMFM && formatBinding(b) == "amfm");
  CHECK(parseBinding("station:FM:97300", b) && b.action == Action::Station && b.band == Band::FM && b.khz == 97300);
  CHECK(formatBinding(b) == "station:FM:97300");
  CHECK(parseBinding("station:SW:9410", b) && b.band == Band::SW);
  CHECK(!parseBinding("station:FM:5", b) && b.action == Action::None);       // off the band
  CHECK(!parseBinding("station:XX:97300", b) && !parseBinding("station:FM", b) && !parseBinding("station:FM:97x", b));
  CHECK(!parseBinding("am:extra", b) && !parseBinding("launch", b) && !parseBinding("", b));
  bool all = true;  // every action round-trips
  for (int i = 0; i < (int)Action::COUNT; i++) {
    Binding x;
    x.action = (Action)i;
    if (x.action == Action::Station) { x.band = Band::AM; x.khz = 1010; }
    if (x.action == Action::Mood) x.mood = "party";
    Binding y;
    all &= parseBinding(formatBinding(x), y) && y.action == x.action && (x.action != Action::Station || y.khz == 1010);
  }
  CHECK(all);
  KnobTurn t;
  CHECK(parseKnobTurn("band", t) && t == KnobTurn::Band && std::string(knobTurnName(KnobTurn::Band)) == "band");
  CHECK(parseBinding("radioPhono", b) && b.action == Action::RadioPhono && parseBinding("storeStation", b) && b.action == Action::StoreStation);
  CHECK(actionWakes(Action::RadioPhono) && !actionWakes(Action::StoreStation));
  int past = 0;
  CHECK(minTurn(-5, -10, -1, past) == MinTurn::Adjust && past == 0);
  CHECK(minTurn(-10, -10, -1, past) == MinTurn::Wait && past == 1);
  CHECK(minTurn(-10, -10, -1, past) == MinTurn::Off && past == 0);
  CHECK(minTurn(-10, -10, -1, past) == MinTurn::Wait && minTurn(-10, -10, 1, past) == MinTurn::Adjust && past == 0);
  CHECK(parseKnobTurn("tune", t) && t == KnobTurn::Tune && std::string(knobTurnName(KnobTurn::Bass)) == "bass" && !parseKnobTurn("x", t));
  HeldTurn h;
  CHECK(parseHeldTurn("profile", h) && h == HeldTurn::Profile && !parseHeldTurn("y", h));
  CHECK(holdMsFor(Action::Restart) == 10000 && holdMsFor(Action::Pair) == 3000 && holdMsFor(Action::Music) == 1500);
  CHECK(actionWakes(Action::BandAM) && actionWakes(Action::Station) && actionWakes(Action::Internet) && !actionWakes(Action::Mute) && !actionWakes(Action::NextStation));
}

static void testSubnets() {
  uint32_t ip;
  CHECK(parseIPv4("192.168.20.7", ip) && ip == 0xC0A81407 && formatIPv4(ip) == "192.168.20.7");
  CHECK(!parseIPv4("192.168.20", ip) && !parseIPv4("192.168.20.256", ip) && !parseIPv4("1.2.3.4.5", ip) && !parseIPv4("a.b.c.d", ip) && !parseIPv4("1..2.3", ip));
  std::vector<Subnet> v;
  CHECK(parseSubnets("192.168.20.0/24, 10.0.30.15;10.1.0.9/22", v) && v.size() == 3);
  CHECK(v[0].net == 0xC0A81400 && v[0].first() == 0xC0A81401 && v[0].last() == 0xC0A814FE && v[0].size() == 254);
  CHECK(v[1].prefix == 32 && v[1].first() == v[1].last() && v[1].size() == 1);
  CHECK(v[2].net == 0x0A010000 && v[2].size() == 1022);
  std::vector<Subnet> w;
  CHECK(!parseSubnets("10.0.0.0/16", w) && !parseSubnets("192.168.1.0/", w) && !parseSubnets("192.168.1.0/24, nope", w) && w.empty());
  CHECK(parseSubnets("  ", w) && w.empty());
  Subnet o = ownSubnet(0xC0A80142, 0xFFFFFF00);
  CHECK(o.prefix == 24 && o.net == 0xC0A80100);
  o = ownSubnet(0x0A0A0505, 0xFFFF0000);  // a /16 home network: only the /24 around us
  CHECK(o.prefix == 24 && o.net == 0x0A0A0500);
}

static void testLocalFcc() {
  // Shaped like the FM / AM Query pipe output (fields located by content, not position).
  const char* fmA = "|WAAA        |97.3  MHz  |FM  |247 |ND  |H |B   |-  |LIC   |HARTFORD                |CT |US |BLH-20100101AAA |50.0  kW  |50.0  kW  |150.0 |150.0 |12345   |N |41 |45 |36.00 |W  |72 |40 |48.00 |EXAMPLE MEDIA LLC |12.30 km |7.64 mi |123.40 deg |";
  const char* fmB = "|WBBB        |97.3  MHz  |FM  |247 |ND  |  |A   |-  |LIC   |NEW LONDON              |CT |US |BLH-20100101BBB |3.0   kW  |3.0   kW  |90.0  |90.0  |22222   |N |41 |21 |0.00  |W  |72 |6  |0.00  |OTHER LLC |80.00 km |49.7 mi |140.0 deg |";
  const char* fx  = "|W247XX      |97.3  MHz  |FX  |247 |ND  |  |D   |-  |LIC   |MIDDLETOWN              |CT |US |BLFT-1 |0.25  kW  |0.25  kW  |30.0  |30.0  |33333   |N |41 |33 |0.00  |W  |72 |39 |0.00  |TRANSLATOR INC |25.00 km |15.5 mi |170.0 deg |";
  const char* cp  = "|WCCC        |99.1  MHz  |FM  |256 |ND  |  |A   |-  |CP    |ENFIELD                 |CT |US |BPH-1 |6.0   kW  |6.0   kW  |100.0 |100.0 |44444   |N |41 |58 |0.00  |W  |72 |35 |0.00  |NEW LLC |10.00 km |6.2 mi |10.0 deg |";
  const char* amD = "|WDDD        |1010  kHz  |    |    |DA2 |Daytime   |B  |  |LIC   |HARTFORD                |CT |US |BL-1 |50.0  kW |  |  |  |55555   |N |41 |46 |0.00  |W  |72 |40 |0.00  |AM CO |5.00 km |3.1 mi |0.0 deg |";
  const char* amN = "|WDDD        |1010  kHz  |    |    |DA2 |Nighttime |B  |  |LIC   |HARTFORD                |CT |US |BL-1 |5.0   kW |  |  |  |55555   |N |41 |46 |0.00  |W  |72 |40 |0.00  |AM CO |5.00 km |3.1 mi |0.0 deg |";
  const char* amDay = "|WEEE        |1010  kHz  |    |    |ND  |Daytime   |D  |  |LIC   |SPRINGFIELD             |MA |US |BL-2 |1.0   kW |  |  |  |66666   |N |42 |6  |0.00  |W  |72 |35 |0.00  |SMALL AM |40.00 km |25 mi |0.0 deg |";
  FccRecord r;
  CHECK(parseFccLine(fmA, r) && r.call == "WAAA" && r.band == Band::FM && r.khz == 97300 && r.service == "FM");
  CHECK(r.status == "LIC" && r.city == "HARTFORD" && r.state == "CT" && r.kw == 50.0f && r.hasPos);
  CHECK(r.lat > 41.75 && r.lat < 41.77 && r.lon < -72.67 && r.lon > -72.69);
  CHECK(parseFccLine(amN, r) && r.band == Band::AM && r.khz == 1010 && r.hours == "Nighttime" && r.kw == 5.0f);
  CHECK(!parseFccLine("", r) && !parseFccLine("Callsign|Frequency|Service", r) && !parseFccLine("|WXYZ|97.3 MHz|FM|", r));
  CHECK(!parseFccLine("|WAAA |200.0  MHz |FM |1|2|3|4|5|LIC|X|CT|US|N|41|0|0|W|72|0|0|", r));  // off the band
  std::vector<FccRecord> recs;
  for (const char* l : {fmA, fmB, fx, cp, amD, amN, amDay}) {
    FccRecord x;
    CHECK(parseFccLine(l, x));
    recs.push_back(x);
  }
  double lat = 41.7637, lon = -72.6851;  // Hartford
  auto loc = pickLocal(recs, lat, lon, 120, 150);
  CHECK(loc.size() == 2);  // 97.3 and 1010 (the 99.1 construction permit is dropped)
  const LocalFrequency* fm = nullptr;
  const LocalFrequency* am = nullptr;
  for (const auto& g : loc) (g.band == Band::FM ? fm : am) = &g;
  // 3 kW at 66 km out-scores 250 W at 24 km
  CHECK(fm && fm->khz == 97300 && fm->picks.size() == 3);
  CHECK(fm->picks[0].call == "WAAA" && fm->picks[1].call == "WBBB" && fm->picks[2].call == "W247XX");
  CHECK(am && am->picks.size() == 2 && am->picks[0].call == "WDDD" && am->picks[0].kw == 50.0f && !am->picks[0].daytimeOnly);
  CHECK(am->picks[1].call == "WEEE" && am->picks[1].daytimeOnly);
  auto near = pickLocal(recs, lat, lon, 20, 150);  // tight FM radius: only the nearby one
  for (const auto& g : near)
    if (g.band == Band::FM) CHECK(g.picks.size() == 1 && g.picks[0].call == "WAAA");
  std::string base;
  CHECK(usCallSign("WXQB", &base) && base == "WXQB" && usCallSign("KAB") && usCallSign("WXQB-FM", &base) && base == "WXQB");
  CHECK(!usCallSign("CBC") && !usCallSign("W256XX") && !usCallSign("Jazz") && !usCallSign("WX") && !usCallSign("WXQB-ZZ"));
  int d, m, s;
  toDms(41.7637, d, m, s);
  CHECK(d == 41 && m == 45 && s == 49);
  toDms(-72.6851, d, m, s);
  CHECK(d == 72 && m == 41 && s == 6);
  CHECK(distanceKm(41.7637, -72.6851, 41.3, -72.1) > 65 && distanceKm(41.7637, -72.6851, 41.3, -72.1) < 75);
}

static void testHaptic() {
  const float DEG = 3.14159265f / 180;
  HapticConfig c;
  c.minPos = 0; c.maxPos = 2; c.width = 40 * DEG; c.detent = 0.9f; c.endStop = 1;
  Haptic h;
  h.setZero(1.0f);  // arrow at position 0 when the shaft reads 1.0 rad
  h.configure(c, 1.0f);
  CHECK(h.position() == 0);
  // Slightly clockwise of notch 0: pulled back (negative torque), still position 0.
  float t = h.update(1.0f + 10 * DEG, 0);
  CHECK(t < 0 && h.position() == 0);
  // Past half way: falls into notch 1, pulled forward toward its centre.
  t = h.update(1.0f + 25 * DEG, 0);
  CHECK(h.position() == 1 && t > 0);
  // Centred: no torque.
  t = h.update(1.0f + 40 * DEG, 0);
  CHECK(fabsf(t) < 0.01f && h.position() == 1);
  // Past the top end (notch 2 at 80 deg): firm push back, stays at 2.
  t = h.update(1.0f + 100 * DEG, 0);
  CHECK(h.position() == 2 && t < -0.5f);
  // Below the bottom end: push forward.
  t = h.update(1.0f - 20 * DEG, 0);
  CHECK(h.position() == 0 && t > 0.5f);
  // Move to notch 2 from notch 0: drives forward until there.
  h.update(1.0f, 0);
  h.moveTo(2);
  CHECK(h.moving() && h.update(1.0f, 0) > 0);
  CHECK(!(h.update(1.0f + 80 * DEG, 0), h.moving()) && h.position() == 2);
  // A hand turning hard against the move cancels it.
  h.moveTo(0);
  h.update(1.0f + 60 * DEG, 12.0f);
  CHECK(!h.moving());
  // Off click: the notch below the minimum clicks harder than an ordinary one.
  HapticConfig o; o.minPos = -11; o.maxPos = 10; o.width = 15 * DEG; o.detent = 0.4f; o.offClick = true;
  Haptic a, b;
  a.setZero(0); a.configure(o, 0);
  HapticConfig n = o; n.offClick = false;
  b.setZero(0); b.configure(n, 0);
  CHECK(fabsf(a.update(4 * DEG, 0)) > fabsf(b.update(4 * DEG, 0)) * 2);
  // Reconfiguring keeps the arrow calibration and finds the current notch.
  a.configure(o, 30 * DEG);
  CHECK(a.position() == -9 && a.zero() == 0);
  // Unbounded (free) knob: positions run on, no end stops.
  HapticConfig f; f.bounded = false; f.width = 15 * DEG; f.detent = 0.15f;
  Haptic fr; fr.setZero(0); fr.configure(f, 0);
  fr.update(-200 * DEG, 0);
  CHECK(fr.position() < -10);

  // Protocol round trips.
  uint8_t buf[16];
  CHECK(encodeConfig(o, buf) == KNOB_CONFIG_LEN);
  HapticConfig d;
  CHECK(decodeConfig(buf, KNOB_CONFIG_LEN, d) && d.minPos == -11 && d.maxPos == 10 && d.offClick && d.bounded);
  CHECK(fabsf(d.width - o.width) < 0.0002f && fabsf(d.detent - 0.4f) < 0.01f);
  buf[0] = KNOB_MOVE;
  CHECK(!decodeConfig(buf, KNOB_CONFIG_LEN, d));
  KnobStatus st; st.position = -300; st.pushes = 7; st.pressed = true; st.sensorOk = true;
  encodeStatus(st, buf);
  KnobStatus r;
  CHECK(decodeStatus(buf, KNOB_STATUS_LEN, r) && r.position == -300 && r.pushes == 7 && r.pressed && !r.moving && r.sensorOk);
  buf[0] = 'X';
  CHECK(!decodeStatus(buf, KNOB_STATUS_LEN, r));
  CHECK(encodeMove(1234, buf) == 3 && buf[0] == KNOB_MOVE);
  CHECK(positionDelta(-32768, 32767) == 1 && positionDelta(5, 3) == 2);

  // Feel and arrow positions per knob job.
  HapticConfig v = hapticFor(KnobTurn::Volume, false, 2, Band::FM);
  CHECK(v.minPos == 0 && v.maxPos == 50 && v.bounded && !v.offClick);
  HapticConfig tn = hapticFor(KnobTurn::Treble, true, 2, Band::FM);
  CHECK(tn.minPos == -11 && tn.maxPos == 10 && tn.offClick);
  HapticConfig tu = hapticFor(KnobTurn::Tune, false, 2, Band::FM);
  CHECK(tu.minPos == 0 && tu.maxPos == 200);  // 88.0-108.0 MHz in 0.1 MHz steps
  CHECK(hapticFor(KnobTurn::Band, false, 0, Band::AM).detent == 0 && hapticFor(KnobTurn::Band, false, 3, Band::AM).detent > 0.9f);
  CHECK(!hapticFor(KnobTurn::None, false, 2, Band::AM).bounded);
  KnobValues kv; kv.volume = 40; kv.treble = 3; kv.band = Band::SW; kv.khz = 9410;
  int16_t pos;
  CHECK(positionFor(KnobTurn::Volume, false, kv, pos) && pos == 20);
  CHECK(positionFor(KnobTurn::Treble, true, kv, pos) && pos == 3);
  CHECK(positionFor(KnobTurn::Band, false, kv, pos) && pos == 1);
  CHECK(positionFor(KnobTurn::Tune, false, kv, pos) && pos == (9410 - 9300) / 5);
  kv.power = false;
  CHECK(positionFor(KnobTurn::Treble, true, kv, pos) && pos == -11);  // off: tone knob in its off notch
  CHECK(positionFor(KnobTurn::Volume, false, kv, pos) && pos == 20);
  kv.onRadio = false;
  CHECK(!positionFor(KnobTurn::Band, false, kv, pos) && !positionFor(KnobTurn::Tune, false, kv, pos));
  CHECK(!positionFor(KnobTurn::None, false, kv, pos));
  int past = 0;
  CHECK(minTurn(-10, -10, -1, past, 1) == MinTurn::Off);
}


// FCC AM/FM Query output in its real layout (stations, places, owners and numbers made up): the shapes the parser must handle.
static void testFccReal() {
  const char* lines[] = {
      "|KXAA-FM     |88.7  MHz |FM |204 |DA  |                    |A  |-  |LIC    |NORTHFIELD               |OK |US |BLED-20120101AAA    |0.001  kW |0.44   kW |260.9   |260.9   |900001     |N |35 |2  |53.2  |W |97  |18 |35.9  |EXAMPLE FOUNDATION                                                          |  50.27 km |  31.24 mi |158.05 deg |517.5  m|517.5  m|-         |0.      |1000001 |       m|201201011 |41f8dd72b2eba195c3fa61162ce7fa96   |53f47586cae2dd9032e1558808fa002b   |",
      "|KXAB-FM     |93.7  MHz |FM |229 |ND  |H                   |C0 |-  |LIC    |MIDLAND                  |OK |US |BLH-19870101AA      |100.   kW |100.   kW |307.0   |307.0   |90002      |N |34 |35 |3.7   |W |97  |54 |42.0  |EXAMPLE BROADCASTING, INC.                                                  | 104.60 km |  64.99 mi |200.24 deg |488.   m|488.0  m|-         |-       |1000002 |       m|198701010 |3350effa8a5843e60256bf5d95f7e84d   |33c9ea8dfd85d2e8187a01005bdb9f5a   |",
      "|KXAB-FM     |93.7  MHz |FS |229 |ND  |H                   |C0 |-  |LIC    |MIDLAND                  |OK |US |BXLH-20010101AAB    |100.   kW |100.   kW |281.0   |281.0   |90002      |N |34 |35 |3.7   |W |97  |54 |42.0  |EXAMPLE BROADCASTING, INC.                                                  | 104.60 km |  64.99 mi |200.24 deg |463.   m|463.0  m|-         |-       |1000002 |       m|200101011 |900919956b470f443fcb551b71f01495   |7c9ccd782c70b37bdd639969ef2b27fe   |",
      "|KXAC(FM)    |96.9  MHz |FA |245 |ND  |                    |C0 |-  |USE    |PINE HOLLOW              |OK |US |-                   |-      kW |-      kW |-       |-       |900003     |N |35 |37 |44.0  |W |97  |39 |20.5  |-                                                                           |  21.92 km |  13.62 mi |324.95 deg |-      m|-      m|-         |-       |-       |       m|0         |10000-2019-01-01                   |-                                  |",
      "|KXAD        |1060  kHz |AM |    |DAY |Daytime             |D  |-  |LIC    |EASTON                   |OK |US |BL-20200101AAC         |15.0   kW |           |A       |-       |90004      |N |34 |52 |27.1  |W |96  |15 |43.8  |EXAMPLE RADIO, LLC                                                          | 131.72 km |  81.85 mi |119.70 deg |1000003   |1ea1ab5beb3f969e4cd3beede36b3dc9   |88c3bb2367d2347a71f69f66a967d07d   |",
      "|KXAD        |1060  kHz |AM |    |CRI |Critical Hours      |D  |-  |LIC    |EASTON                   |OK |US |BL-20200101AAC         |5.0    kW |           |A       |-       |90004      |N |34 |52 |27.1  |W |96  |15 |43.8  |EXAMPLE RADIO, LLC                                                          | 131.72 km |  81.85 mi |119.70 deg |1000003   |1ea1ab5beb3f969e4cd3beede36b3dc9   |a4f7aceeab5bd6f8bd5631510bfcb81d   |",
      "|KXAE        |1380  kHz |AM |    |DAY |Daytime             |D  |B  |LIC    |MIDVALE                  |OK |US |BL-1234                |1.0    kW |           |A       |-       |9005       |N |35 |28 |27.7  |W |97  |29 |41.9  |EXAMPLE MEDIA GROUP LLC                                                     |   2.08 km |   1.29 mi | 68.83 deg |100004    |7d65066b33c48218b2b0ac6ea17e5f25   |44ac427e6abee9506828d9fa9ccf24fe   |",
      "|KXAE        |1380  kHz |AM |    |NIG |Nighttime           |D  |B  |LIC    |MIDVALE                  |OK |US |BL-1234                |0.049  kW |           |A       |-       |9005       |N |35 |28 |27.7  |W |97  |29 |41.9  |EXAMPLE MEDIA GROUP LLC                                                     |   2.08 km |   1.29 mi | 68.83 deg |100004    |7d65066b33c48218b2b0ac6ea17e5f25   |1f7cbb0b5ae522a2e8bcae5186aafb1d   |",
  };
  std::vector<FccRecord> recs;
  int parsed = 0;
  for (const char* l : lines) {
    FccRecord r;
    if (parseFccLine(l, r)) { recs.push_back(r); parsed++; }
  }
  CHECK(parsed == 7);  // the allotment line with "KXAC(FM)" isn't a station
  CHECK(recs[0].call == "KXAA-FM" && recs[0].kw > 0.43f && recs[0].kw < 0.45f);  // vertical-only power
  CHECK(recs[3].hours == "Daytime" && recs[4].hours == "Critical Hours" && recs[6].hours == "Nighttime");
  CHECK(recs[5].city == "MIDVALE" && recs[5].state == "OK" && recs[5].khz == 1380);
  auto g = pickLocal(recs, 35.4676, -97.5164, 120, 150);
  int fmMain = 0;
  for (const auto& x : g) {
    if (x.khz == 93700) { fmMain++; CHECK(x.picks.size() == 1 && x.picks[0].service == "FM"); }  // backup (FS) dropped
    if (x.khz == 1060) CHECK(x.picks[0].daytimeOnly && x.picks[0].kw == 15.0f);   // critical hours is still daytime
    if (x.khz == 1380) CHECK(!x.picks[0].daytimeOnly && x.picks[0].kw == 1.0f && x.picks[0].km < 3);
  }
  CHECK(fmMain == 1);
}

// Feed `secs` of audio: left/right generators give a sample in -1..1 at time t.
template <class FL, class FR>
static void feed(MusicAnalyzer& a, float secs, FL fl, FR fr, float& t) {
  const float fs = 16000;
  int32_t buf[512];
  for (int blk = 0; blk < (int)(secs * fs / 256); blk++) {
    for (int i = 0; i < 256; i++, t += 1 / fs) {
      buf[2 * i] = (int32_t)(fl(t) * 2.0e9f);
      buf[2 * i + 1] = (int32_t)(fr(t) * 2.0e9f);
    }
    a.process(buf, 256);
  }
}

static void testMusic() {
  const float PI2 = 2 * 3.14159265f;
  float t = 0;
  {  // nothing fitted: the input line reads all zeros
    MusicAnalyzer a(16000);
    feed(a, 3, [](float) { return 0.0f; }, [](float) { return 0.0f; }, t);
    CHECK(!a.features().present && !a.features().active && a.features().level == 0);
  }
  {  // bass only on the sub channel: the low bands lead
    MusicAnalyzer a(16000);
    feed(a, 2, [&](float x) { return 0.3f * std::sin(PI2 * 100 * x); }, [](float) { return 0.0f; }, t);
    const auto& f = a.features();
    CHECK(f.present && f.active && f.level > 0.8f && f.bass > 0.8f);
    CHECK(f.bands[1] > 0.8f && f.bands[6] < 0.3f);
  }
  {  // full range on the right takes over the bands: 1.6 kHz lights band 5
    MusicAnalyzer a(16000);
    auto quiet = [](float x) { return 0.05f * std::sin(2 * 3.14159265f * 60 * x); };
    feed(a, 4, quiet, [&](float x) { return 0.3f * std::sin(PI2 * 1600 * x); }, t);
    const auto& f = a.features();
    CHECK(f.bands[5] > 0.8f && f.bands[1] < 0.3f);
  }
  {  // bass thumps twice a second: about two beats a second
    MusicAnalyzer a(16000);
    auto thump = [&](float x) { float ph = std::fmod(x, 0.5f); return ph < 0.08f ? 0.5f * std::sin(PI2 * 60 * x) : 0.01f * std::sin(PI2 * 60 * x); };
    feed(a, 2, thump, [](float) { return 0.0f; }, t);
    uint32_t b0 = a.features().beats;
    feed(a, 4, thump, [](float) { return 0.0f; }, t);
    uint32_t got = a.features().beats - b0;
    CHECK(got >= 7 && got <= 9);
  }
}

static void testLightFx() {
  MusicFeatures m;
  FxState st;
  FxPixel px[16];
  renderFx(LightFx::Steady, 1, 0.5f, 1000, m, st, 10, px);
  CHECK(px[0].k == 1 && px[9].hueShift == 0);
  renderFx(LightFx::Breathe, 1, 0.5f, 2000, m, st, 10, px);  // a second in: a quarter of the way, half dipped
  CHECK(std::fabs(px[3].k - 0.5f) < 0.01f);
  renderFx(LightFx::MusicVu, 1, 0.5f, 3000, m, st, 10, px);  // no sound: gentle breathe, never dark
  CHECK(px[0].k >= 0.5f && px[9].k == px[0].k);
  m.present = m.active = true;
  m.level = 0.45f;
  renderFx(LightFx::MusicVu, 1, 0.5f, 3020, m, st, 10, px);  // fills 4.5 of 10 from the left
  CHECK(px[0].k == 1 && px[3].k == 1 && px[4].k > 0.4f && px[4].k < 0.6f && px[5].k == 0);
  for (int b = 0; b < MUSIC_BANDS; b++) m.bands[b] = b == 0 ? 1.0f : 0.0f;
  renderFx(LightFx::MusicSpectrum, 1, 0.5f, 3040, m, st, 16, px);
  CHECK(px[0].k == 1 && px[1].k == 1 && px[2].k == 0 && px[15].k == 0);
  m.beats = 1;
  renderFx(LightFx::MusicBeat, 1, 0.5f, 3060, m, st, 4, px);
  CHECK(px[0].k > 0.95f);
  renderFx(LightFx::MusicBeat, 1, 0.5f, 3660, m, st, 4, px);  // decays after the beat
  CHECK(px[0].k < 0.1f);
  uint8_t r = 255, g = 0, b = 0;
  hueRotate(r, g, b, 120);
  CHECK(r == 0 && g == 255 && b == 0);
  r = g = b = 0;
  hueRotate(r, g, b, 90);  // warm white only: nothing to turn
  CHECK(r == 0 && g == 0 && b == 0);
  {  // rainbow: a full turn of colors across the scale, moving along over time
    FxState rs;
    MusicFeatures q;
    renderFx(LightFx::Rainbow, 1, 0.5f, 100, q, rs, 12, px);
    CHECK(px[0].hue >= 0 && std::fabs(std::fmod(px[6].hue - px[0].hue + 360, 360.0f) - 180) < 1);
    float h0 = px[0].hue;
    renderFx(LightFx::Rainbow, 1, 0.5f, 600, q, rs, 12, px);  // half a second later: moved 18 degrees
    CHECK(std::fabs(std::fmod(h0 - px[0].hue + 360, 360.0f) - 18) < 1);
    FxState fast;  // speed at the top end runs 4x
    renderFx(LightFx::Rainbow, 1, 1.0f, 100, q, fast, 12, px);
    h0 = px[0].hue;
    renderFx(LightFx::Rainbow, 1, 1.0f, 600, q, fast, 12, px);
    CHECK(std::fabs(std::fmod(h0 - px[0].hue + 360, 360.0f) - 72) < 1);
    renderFx(LightFx::Scanner, 1, 0.5f, 700, q, rs, 12, px);  // one bright spot, the rest dark
    int lit = 0;
    for (int i = 0; i < 12; i++) lit += px[i].k > 0.5f;
    CHECK(lit >= 1 && lit <= 3);
  }
  r = g = b = 0;
  hueColor(240, r, g, b);
  CHECK(r == 0 && g == 0 && b == 255);
  LightFx f;
  CHECK(lightFxFromName("rainbow", f) && f == LightFx::Rainbow && lightFxFromName("musicSpectrum", f) && f == LightFx::MusicSpectrum && !lightFxFromName("x", f));
}

static void testLedPower() {
  uint8_t px[48 * 4] = {};
  CHECK(ledCurrentMa(px, 48) == 48 && ledPowerScale(px, 48, 2000) == 1.0f);  // all off: idle only
  for (int i = 0; i < 48; i++) px[i * 4 + 3] = 255;                         // warm white only, full
  CHECK(ledCurrentMa(px, 48) == 48 * 21 && ledPowerScale(px, 48, 2000) == 1.0f);
  for (auto& b : px) b = 255;                                                // everything full on
  uint32_t ma = ledCurrentMa(px, 48);
  CHECK(ma == 48 * 81);
  float k = ledPowerScale(px, 48, 2000);
  CHECK(k > 0.49f && k < 0.51f);                                             // (2000-48)/(3888-48)
  CHECK(ledPowerScale(px, 48, 10) == 0.0f);
}


#include "upnp.h"
static void testUpnp() {
  using namespace shantyman;
  CHECK(xmlUnescape("a &amp; b &lt;c&gt; &#233; &#x263A;") == "a & b <c> \xC3\xA9 \xE2\x98\xBA");
  {  // media servers announcing themselves
    SsdpNotify a = parseSsdpNotify("NOTIFY * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nNT: urn:schemas-upnp-org:device:MediaServer:1\r\n"
                                   "NTS: ssdp:alive\r\nLocation: http://192.168.1.40:49152/usb.xml\r\nUSN: uuid:abc::urn:schemas-upnp-org:device:MediaServer:1\r\n\r\n");
    CHECK(a.ok && a.alive && a.usn == "uuid:abc" && a.host == "192.168.1.40");
    SsdpNotify b = parseSsdpNotify("NOTIFY * HTTP/1.1\r\nNT: urn:schemas-upnp-org:service:ContentDirectory:1\r\nNTS: ssdp:byebye\r\nUSN: uuid:abc::urn:schemas-upnp-org:service:ContentDirectory:1\r\n\r\n");
    CHECK(b.ok && !b.alive && b.usn == "uuid:abc");
    CHECK(!parseSsdpNotify("NOTIFY * HTTP/1.1\r\nNT: urn:schemas-upnp-org:device:MediaRenderer:1\r\nNTS: ssdp:alive\r\nUSN: uuid:r\r\nLOCATION: http://1.2.3.4/\r\n\r\n").ok);
    CHECK(!parseSsdpNotify("HTTP/1.1 200 OK\r\nST: urn:schemas-upnp-org:device:MediaServer:1\r\nUSN: uuid:x\r\n\r\n").ok);
  }
  CHECK(ssdpLocation("HTTP/1.1 200 OK\r\nST: x\r\nLocation: http://192.168.1.5:32469/DeviceDescription.xml\r\n\r\n") ==
        "http://192.168.1.5:32469/DeviceDescription.xml");
  CHECK(resolveUrl("http://h:1/a/desc.xml", "/cd/control") == "http://h:1/cd/control");
  CHECK(resolveUrl("http://h:1/a/desc.xml", "cd/control") == "http://h:1/a/cd/control");
  CHECK(resolveUrl("http://h:1/a/desc.xml", "http://x/y") == "http://x/y");
  // Plex-style description (relative control URL, no URLBase)
  std::string desc = "<root><device><friendlyName>Plex Media Server: den</friendlyName><serviceList>"
    "<service><serviceType>urn:schemas-upnp-org:service:ConnectionManager:1</serviceType><controlURL>/cm</controlURL></service>"
    "<service><serviceType>urn:schemas-upnp-org:service:ContentDirectory:1</serviceType><controlURL>/ContentDirectory/control.xml</controlURL></service>"
    "</serviceList></device></root>";
  MediaServer ms;
  CHECK(parseMediaServer(desc, "http://192.168.1.5:32469/DeviceDescription.xml", ms));
  CHECK(ms.name == "Plex Media Server: den");
  CHECK(ms.controlUrl == "http://192.168.1.5:32469/ContentDirectory/control.xml");
  MediaServer none;
  CHECK(!parseMediaServer("<root><friendlyName>TV</friendlyName></root>", "http://x/", none));
  CHECK(parseDuration("0:03:12.500") == 192500);
  CHECK(parseDuration("1:00:00") == 3600000);
  // Browse response: DIDL escaped inside <Result>
  std::string didl = "<DIDL-Lite xmlns:dc=\"x\" xmlns:upnp=\"y\">"
    "<container id=\"7\" parentID=\"0\" childCount=\"12\"><dc:title>Kind of Blue</dc:title><upnp:artist>Miles Davis</upnp:artist>"
    "<upnp:albumArtURI>http://s/art/7.jpg</upnp:albumArtURI><upnp:class>object.container.album.musicAlbum</upnp:class></container>"
    "<item id=\"7/1\" parentID=\"7\"><dc:title>So What</dc:title><dc:creator>Miles Davis</dc:creator><upnp:album>Kind of Blue</upnp:album>"
    "<upnp:class>object.item.audioItem.musicTrack</upnp:class>"
    "<res protocolInfo=\"http-get:*:image/jpeg:*\">http://s/thumb.jpg</res>"
    "<res duration=\"0:09:22.000\" protocolInfo=\"http-get:*:audio/flac:*\">http://s/t/1.flac?a=1&amp;b=2</res></item>"
    "<item id=\"v1\"><dc:title>Movie</dc:title><upnp:class>object.item.videoItem</upnp:class><res>http://s/v.mp4</res></item>"
    "</DIDL-Lite>";
  std::string soap = "<s:Envelope><s:Body><u:BrowseResponse><Result>" + xmlEscape(didl) +
    "</Result><NumberReturned>3</NumberReturned><TotalMatches>3</TotalMatches></u:BrowseResponse></s:Body></s:Envelope>";
  BrowseResult br = parseBrowse(soap);
  CHECK(br.ok && br.total == 3);
  CHECK(br.entries.size() == 2);  // the video is skipped
  CHECK(br.entries[0].container && br.entries[0].id == "7" && br.entries[0].children == 12);
  CHECK(br.entries[0].title == "Kind of Blue" && br.entries[0].art == "http://s/art/7.jpg");
  CHECK(!br.entries[1].container && br.entries[1].title == "So What" && br.entries[1].artist == "Miles Davis");
  CHECK(br.entries[1].url == "http://s/t/1.flac?a=1&b=2" && br.entries[1].durMs == 562000);
  std::string m = makeM3u(br.entries, 0);
  CHECK(m.find("#EXTM3U\n") == 0);
  CHECK(m.find("#EXTINF:562,Miles Davis - So What\nhttp://s/t/1.flac?a=1&b=2\n") != std::string::npos);
  CHECK(m.find("art/7") == std::string::npos);  // containers aren't listed
  CHECK(browseRequest("a&b", 0, 50).find("<ObjectID>a&amp;b</ObjectID>") != std::string::npos);
  CHECK(!parseBrowse("<s:Fault/>").ok);
}


#include "link_proto.h"
static void testLinkProto() {
  using namespace shantyman;
  std::string line = linkEncode("{\"t\":\"hello\",\"v\":\"1\"}");
  CHECK(line.back() == '\n');
  std::string j;
  CHECK(linkDecode(line, j) && j == "{\"t\":\"hello\",\"v\":\"1\"}");
  std::string bad = line; bad[3] = 'X';
  CHECK(!linkDecode(bad, j));
  CHECK(!linkDecode("{}", j));
  CHECK(linkDecode(line.substr(0, line.size() - 1) + "\r\n", j));
  CHECK(crc8("123456789", 9) == 0xF4);  // CRC-8/SMBUS check value
  CHECK(commandAllowed(Role::Guest, "volume") && !commandAllowed(Role::Guest, "favorite"));
  // The content location is members' and admins'; the radio's own location stays the admin's.
  CHECK(!commandAllowed(Role::Guest, "setPlace") && commandAllowed(Role::Member, "setPlace"));
  CHECK(!commandAllowed(Role::Guest, "prefetchPlace") && commandAllowed(Role::Member, "prefetchPlace"));
  // Limited profiles: play and pick, no fine-tuning, nothing saved.
  CHECK(commandAllowed(Role::Limited, "volume") && commandAllowed(Role::Limited, "mood") && commandAllowed(Role::Limited, "lightScene"));
  // A power cut: anyone can turn the emergency light on or off; only admins set up the battery.
  CHECK(commandAllowed(Role::Guest, "outageLight") && commandAllowed(Role::Limited, "outageLight"));
  CHECK(!commandAllowed(Role::Guest, "mainsConfig") && !commandAllowed(Role::Member, "mainsConfig") && commandAllowed(Role::Admin, "mainsConfig"));
  CHECK(commandAllowed(Role::Limited, "moodSave") && commandAllowed(Role::Limited, "lightSceneDefault") && commandAllowed(Role::Limited, "ovrReset") &&
        !commandAllowed(Role::Limited, "moodShare") && !commandAllowed(Role::Limited, "lightSceneSave") && !commandAllowed(Role::Guest, "moodSave"));
  CHECK(!commandAllowed(Role::Limited, "treble") && !commandAllowed(Role::Limited, "lightColor") &&
        !commandAllowed(Role::Limited, "saveProfile") && !commandAllowed(Role::Limited, "guest") && !commandAllowed(Role::Limited, "favorite"));
  CHECK(requestAllowed(Role::Limited, "GET", "/api/art") && !requestAllowed(Role::Limited, "POST", "/api/stations") && !requestAllowed(Role::Limited, "GET", "/api/backup"));
  CHECK(std::string(roleName(Role::Limited)) == "limited");
  CHECK(commandAllowed(Role::Guest, "source") && commandAllowed(Role::Guest, "mood") && commandAllowed(Role::Guest, "lightScene"));
  CHECK(!commandAllowed(Role::Guest, "treble") && !commandAllowed(Role::Guest, "lightColor") && !commandAllowed(Role::Guest, "brightness") &&
        !commandAllowed(Role::Guest, "setPlace") && !commandAllowed(Role::Limited, "setPlace"));
  CHECK(commandAllowed(Role::Guest, "wxSilence") && commandAllowed(Role::Limited, "weatherRadio") && !commandAllowed(Role::Member, "wxConfig") && !commandAllowed(Role::Member, "wxTest"));
  CHECK(!commandAllowed(Role::Member, "moodsReset") && !commandAllowed(Role::Member, "lightScenesReset") && commandAllowed(Role::Admin, "moodsReset"));
  CHECK(lowerRole(Role::Admin, Role::Limited) == Role::Limited && lowerRole(Role::Member, Role::Admin) == Role::Member);
  { Role x; CHECK(roleFromName("limited", x) && x == Role::Limited); }
  CHECK(commandAllowed(Role::Guest, "endMood") && !commandAllowed(Role::Guest, "moodSave"));
  // Guests play and pick the radio's moods, looks and sound profiles whole; no fine-tuning.
  CHECK(commandAllowed(Role::Guest, "mood") && commandAllowed(Role::Guest, "lightScene") && commandAllowed(Role::Guest, "sleep") &&
        commandAllowed(Role::Guest, "profile") && !commandAllowed(Role::Guest, "lightFx") && !commandAllowed(Role::Guest, "bass"));
  CHECK(!commandAllowed(Role::Guest, "moodSave") && !commandAllowed(Role::Guest, "moodDelete") && !commandAllowed(Role::Guest, "lightSceneSave") &&
        !commandAllowed(Role::Guest, "favoriteN") && commandAllowed(Role::Member, "moodSave"));
  CHECK(!commandAllowed(Role::Guest, "localRange") && commandAllowed(Role::Member, "localRange"));
  CHECK(!commandAllowed(Role::Guest, "setLocation") && !commandAllowed(Role::Member, "setLocation"));
  CHECK(!commandAllowed(Role::Member, "setTz") && commandAllowed(Role::Admin, "setTz"));
  CHECK(!commandAllowed(Role::Member, "haConfig") && commandAllowed(Role::Admin, "haConfig"));
  CHECK(!commandAllowed(Role::Member, "haLinks") && !commandAllowed(Role::Member, "haDevices") && commandAllowed(Role::Admin, "haLinks"));
  CHECK(!commandAllowed(Role::Guest, "haDevices"));
  CHECK(!commandAllowed(Role::Member, "alertDismiss") && commandAllowed(Role::Admin, "alertDismiss"));
  CHECK(commandAllowed(Role::Member, "favorite") && !commandAllowed(Role::Member, "wifiReset"));
  CHECK(commandAllowed(Role::Admin, "wifiReset"));
  CHECK(commandAllowed(Role::Admin, "wifiJoin") && !commandAllowed(Role::Member, "wifiJoin") && !commandAllowed(Role::Member, "wifiScan"));
  CHECK(!commandAllowed(Role::Guest, "wifiJoin") && !commandAllowed(Role::Limited, "wifiScan"));
  CHECK(requestAllowed(Role::Guest, "GET", "/api/lib/browse") && !requestAllowed(Role::Guest, "GET", "/api/stations"));
  CHECK(!requestAllowed(Role::Guest, "POST", "/api/lib/play"));
  CHECK(requestAllowed(Role::Member, "POST", "/api/stations") && !requestAllowed(Role::Member, "GET", "/api/backup"));
  CHECK(requestAllowed(Role::Admin, "POST", "/api/restore") && !requestAllowed(Role::Admin, "GET", "/index.html"));
  Role r;
  CHECK(roleFromName("member", r) && r == Role::Member && !roleFromName("root", r));
}


#include "hub_logic.h"
static void testControlsMore() {
  CHECK(!shantyman::requestAllowed(shantyman::Role::Member, "POST", "/api/viscustom") && shantyman::requestAllowed(shantyman::Role::Admin, "POST", "/api/viscustom"));
  using namespace shantyman;
  Binding b;
  CHECK(parseBinding("mood:party", b) && b.action == Action::Mood && b.mood == "party" && formatBinding(b) == "mood:party");
  CHECK(parseBinding("mood:m0a1b2c3d", b) && b.mood == "m0a1b2c3d");
  CHECK(!parseBinding("mood:", b) && !parseBinding("mood:Bad Id", b) && !parseBinding("mood", b));
  CHECK(parseBinding("playPause", b) && b.action == Action::PlayPause && parseBinding("lights", b) && b.action == Action::Lights);
  KnobTurn t;
  CHECK(parseKnobTurn("brightness", t) && t == KnobTurn::Brightness && parseKnobTurn("mood", t) && t == KnobTurn::Mood);
  // overrides: a knob that's volume normally and lighting in the party mood; a key that does something else
  ControlMap m = defaultControls();
  m.overrides[0].mood = "party"; m.overrides[0].target = 'n'; m.overrides[0].idx = 0; m.overrides[0].hasTurn = true; m.overrides[0].turn = KnobTurn::Brightness;
  m.overrides[1].mood = "party"; m.overrides[1].target = 'k'; m.overrides[1].idx = 2; m.overrides[1].hasTap = true; parseBinding("nextMood", m.overrides[1].tap);
  m.overrideCount = 2;
  CHECK(turnFor(m, 0, "") == KnobTurn::Volume && turnFor(m, 0, "dinner") == KnobTurn::Volume && turnFor(m, 0, "party") == KnobTurn::Brightness);
  CHECK(tapFor(m, 'k', 2, "party").action == Action::NextMood && tapFor(m, 'k', 2, "dinner").action == Action::BandSW);
  CHECK(holdFor(m, 'k', 2, "party").action == Action::Favorite);  // only the tap was overridden
  CHECK(tapFor(m, 't', 0, "").action == Action::None && tapFor(m, 'x', 0, "").action == Action::None);
  // remote buttons: found by code; a mood can give one another job
  m.irCount = 2; m.irCode[0] = "NEF10DF20"; m.irCode[1] = "R3010";
  parseBinding("volUp", m.irTap[0]); parseBinding("power", m.irTap[1]);
  CHECK(irButton(m, "R3010") == 1 && irButton(m, "N00000000") == -1 && irButton(m, "") == -1);
  m.overrides[2].mood = "party"; m.overrides[2].target = 'r'; m.overrides[2].idx = 1; m.overrides[2].hasTap = true; parseBinding("nextMood", m.overrides[2].tap);
  m.overrideCount = 3;
  CHECK(tapFor(m, 'r', 1, "").action == Action::Power && tapFor(m, 'r', 1, "party").action == Action::NextMood);
  CHECK(actionSteps(m.irTap[0].action) && !actionSteps(Action::Power));
  // pot: steady readings don't repeat; a real move reports; the ends snap
  PotFilter p;
  CHECK(p.update(2048) == 500);
  bool quiet = true;
  for (int i = 0; i < 50; i++) quiet &= p.update(2048 + (i % 2 ? 20 : -20)) == -1;
  CHECK(quiet);
  int v = -1; for (int i = 0; i < 40; i++) { int r = p.update(4095); if (r >= 0) v = r; }
  CHECK(v == 1000);
  v = -1; for (int i = 0; i < 60; i++) { int r = p.update(0); if (r >= 0) v = r; }
  CHECK(v == 0);
  WireSrc w; KnobType kt;
  CHECK(parseWireSrc("gpio", w) && w == WireSrc::Gpio && !parseWireSrc("x", w) && parseKnobType("pot", kt) && kt == KnobType::Pot);
}

static void testHubLogic() {
  using namespace shantyman;
  CHECK(cookieValue("a=1; psess=abc123; b=2", "psess") == "abc123");
  CHECK(cookieValue("psess=x", "psess") == "x" && cookieValue("xpsess=1", "psess") == "" && cookieValue("", "psess") == "");
  CHECK(cookieValue("psess=old; __Host-psess=new", "__Host-psess") == "new" && cookieValue("psess=old", "__Host-psess") == "");
  CHECK(validName("Ryan") && validName("Kids room") && !validName("") && !validName(" x") && !validName("a\"b"));
  CHECK(validName(std::string(32, 'a')) && !validName(std::string(33, 'a')));
  CHECK(validPassword("secret") && !validPassword("12345"));
  auto m = mergeFavorites({{96900, 101100}, {101100, 89900}});
  CHECK(m.size() == 3 && m[0] == 96900 && m[1] == 101100 && m[2] == 89900);
  std::vector<uint32_t> f = {1, 2};
  CHECK(toggleFavorite(f, 3) && f.size() == 3);
  CHECK(!toggleFavorite(f, 2) && f.size() == 2 && f[0] == 1 && f[1] == 3);
  std::vector<uint32_t> g = {1, 2, 3};
  CHECK(toggleFavorite(g, 4, 3) && g.size() == 3 && g[0] == 2);  // oldest dropped at the cap
  uint8_t b[] = {0x00, 0xab, 0xff};
  CHECK(toHex(b, 3) == "00abff");
  CHECK(sameSecret("abc", "abc") && !sameSecret("abc", "abd") && !sameSecret("abc", "ab"));
  CHECK(pathOnly("/api/lib?x=1") == "/api/lib" && pathOnly("/a") == "/a");
  CHECK(queryParam("/guest?k=ab%20c+d&x=1", "k") == "ab c d" && queryParam("/guest?kk=1", "k") == "" && queryParam("/g", "k") == "");
}

static std::string hex(const std::string& r) {
  static const char* H = "0123456789abcdef";
  std::string o;
  for (unsigned char c : r) { o += H[c >> 4]; o += H[c & 15]; }
  return o;
}
static void testLightColor() {
  uint32_t c;
  CHECK(rgbHexToRgbw("#ff0000", c) && c == 0xff000000u);
  CHECK(rgbHexToRgbw("ffffff", c) && c == 0x000000ffu);
  CHECK(rgbHexToRgbw("#ff8040", c) && c == 0xbf400040u);
  CHECK(!rgbHexToRgbw("#ff00", c) && !rgbHexToRgbw("#gg0000", c));
  CHECK(rgbwToHex(0xbf400040u) == "#ff8040" && rgbwToHex(0x000000ffu) == "#ffffff");
  CHECK((kelvinToRgbw(2200) >> 24) > 80 && (kelvinToRgbw(2200) & 255) == 255);   // warm: lots of red
  CHECK((kelvinToRgbw(4200) >> 8 & 0xffffff) == 0);                               // neutral: white only
  CHECK((kelvinToRgbw(6500) >> 8 & 255) > 30);                                    // cool: some blue
}

static void testLedLayout() {
  // This build: 29 / 29 / 8, then a back-wall zone of 78, nothing reversed.
  LedLayout L;
  L.n[ZoneSw] = 29; L.n[ZoneAm] = 29; L.n[ZoneDrawer] = 8; L.n[ZoneFirstLight] = 78;
  CHECK(L.total() == 144 && L.start(ZoneFirstLight) == 66 && L.start(ZoneFirstLight + 1) == 144);
  for (uint16_t i = 0; i < 144; i++) CHECK(L.phys(i) == i);
  CHECK(L.phys(200) == 200);
  // Reversed broadcast scale only flips its own LEDs.
  L.rev = 1 << ZoneAm;
  CHECK(L.phys(28) == 28 && L.phys(29) == 57 && L.phys(57) == 29 && L.phys(58) == 58);
  // A second zone (a shelf of 20) after the back wall, wired backwards.
  L.rev = 1 << (ZoneFirstLight + 1);
  L.n[ZoneFirstLight + 1] = 20;
  CHECK(L.total() == 164 && L.phys(143) == 143 && L.phys(144) == 163 && L.phys(163) == 144);
  // A zone of 0 (not fitted) in between changes nothing.
  L.n[ZoneFirstLight + 1] = 0; L.n[ZoneFirstLight + 2] = 10; L.rev = 0;
  CHECK(L.start(ZoneFirstLight + 2) == 144 && L.phys(150) == 150);
  // Own data lines: the back wall (78) stays on the main chain; a shelf (20, reversed) and a bar
  // (10) share pin line 1; a cove (5) is alone on line 2.
  LedLayout M;
  M.n[ZoneSw] = 29; M.n[ZoneAm] = 29; M.n[ZoneDrawer] = 8;
  M.n[ZoneFirstLight] = 78; M.n[ZoneFirstLight + 1] = 20; M.n[ZoneFirstLight + 2] = 10; M.n[ZoneFirstLight + 3] = 5;
  M.chain[ZoneFirstLight + 1] = 1; M.chain[ZoneFirstLight + 2] = 1; M.chain[ZoneFirstLight + 3] = 2;
  M.chain[ZoneSw] = 3;  // ignored: the dial is always on the main chain
  M.rev = 1 << (ZoneFirstLight + 1);
  CHECK(M.chainLength(0) == 144 && M.chainLength(1) == 30 && M.chainLength(2) == 5 && M.chainLength(3) == 0);
  uint8_t c = 9; uint16_t pos = 999;
  CHECK(M.place(0, c, pos) && c == 0 && pos == 0);
  CHECK(M.place(143, c, pos) && c == 0 && pos == 143);
  CHECK(M.place(144, c, pos) && c == 1 && pos == 19);   // the shelf, reversed
  CHECK(M.place(163, c, pos) && c == 1 && pos == 0);
  CHECK(M.place(164, c, pos) && c == 1 && pos == 20);   // the bar follows the shelf on line 1
  CHECK(M.place(174, c, pos) && c == 2 && pos == 0);    // the cove starts its own line
  CHECK(M.place(178, c, pos) && c == 2 && pos == 4);
  CHECK(!M.place(179, c, pos));
  // Every LED lands on exactly one spot.
  bool seen[LED_CHAINS][200] = {};
  for (uint16_t i = 0; i < M.total(); i++) { CHECK(M.place(i, c, pos) && !seen[c][pos]); seen[c][pos] = true; }
}

// IR frames, built the way a receiver sees them (mark, space, mark, ...), with some timing slop.
static std::vector<uint16_t> irPulseDistance(uint16_t hm, uint16_t hs, uint32_t v, int jitter) {
  std::vector<uint16_t> d{uint16_t(hm + jitter), uint16_t(hs - jitter)};
  for (int b = 0; b < 32; b++) { d.push_back(uint16_t(560 + jitter)); d.push_back(uint16_t((v >> b & 1 ? 1690 : 560) - jitter)); }
  d.push_back(560);
  return d;
}
static std::vector<uint16_t> irRc5(uint32_t bits14) {
  std::vector<uint8_t> half;  // 1 = mark
  for (int b = 13; b >= 0; b--) { bool one = bits14 >> b & 1; half.push_back(one ? 0 : 1); half.push_back(one ? 1 : 0); }
  std::vector<uint16_t> d;
  size_t i = 1;  // the first half (a space) isn't seen
  while (i < half.size()) {
    size_t j = i;
    while (j < half.size() && half[j] == half[i]) j++;
    if (j == half.size() && half[i] == 0) break;  // trailing space: no edge after it
    d.push_back(uint16_t((j - i) * 889));
    i = j;
  }
  return d;
}
static void testIr() {
  auto nec = irPulseDistance(9000, 4500, 0xEF10DF20, 0);
  CHECK(irDecode(nec.data(), nec.size()).code == "NEF10DF20");
  auto necSlop = irPulseDistance(9000, 4500, 0xEF10DF20, 90);
  CHECK(irDecode(necSlop.data(), necSlop.size()).code == "NEF10DF20");
  uint16_t rep[] = {9050, 2230, 570};
  IrResult r = irDecode(rep, 3);
  CHECK(r.repeat && r.code.empty());
  auto sam = irPulseDistance(4500, 4500, 0xBF40E0E0, -40);
  CHECK(irDecode(sam.data(), sam.size()).code == "SBF40E0E0");
  // Sony, 12 bits: command 21 (volume up), device 1 -> 0x095
  std::vector<uint16_t> sony{2400};
  for (int b = 0; b < 12; b++) { sony.push_back(600); sony.push_back(0x095 >> b & 1 ? 1200 : 600); }
  CHECK(irDecode(sony.data(), sony.size()).code == "Y0C00095");
  // RC5: the same button with the toggle bit both ways reads the same.
  uint32_t a = 0b11000000010000 | 0, b = a | (1u << 11);
  auto f1 = irRc5(a), f2 = irRc5(b);
  std::string c1 = irDecode(f1.data(), f1.size()).code, c2 = irDecode(f2.data(), f2.size()).code;
  CHECK(c1 == "R3010" && c2 == c1);
  auto f3 = irRc5(0b11000000010001);  // a different command
  CHECK(irDecode(f3.data(), f3.size()).code != c1);
  // Anything else: a stable hash, the same despite small timing differences.
  std::vector<uint16_t> odd1, odd2;
  for (int k = 0; k < 20; k++) { odd1.push_back(k % 3 ? 400 : 1200); odd2.push_back(k % 3 ? 430 : 1150); }
  std::string h1 = irDecode(odd1.data(), odd1.size()).code;
  CHECK(h1.size() == 9 && h1[0] == 'H' && h1 == irDecode(odd2.data(), odd2.size()).code);
  uint16_t noise[] = {300, 200};
  CHECK(irDecode(noise, 2).code.empty());
  CHECK(irCodeValid("NEF10DF20") && irCodeValid("R3010") && !irCodeValid("X12") && !irCodeValid("Nef") && !irCodeValid("N"));

  // Press and hold: volume steps repeat after the delay; a plain action fires once.
  IrPresses p;
  IrResult press; press.code = "NEF10DF20";
  IrResult held; held.repeat = true;
  CHECK(p.feed(press, 1000, true) == IrPresses::Press);
  uint32_t t = 1000; int fired = 0;
  for (int k = 0; k < 10; k++) { t += 108; if (p.feed(held, t, true) == IrPresses::Repeat) fired++; }  // ~1.1 s held
  CHECK(fired >= 3 && fired <= 5);
  IrPresses q;
  CHECK(q.feed(press, 0, false) == IrPresses::Press);
  for (int k = 1; k < 10; k++) CHECK(q.feed(press, k * 100, false) == IrPresses::Nothing);  // same frame again: held, no repeat
  CHECK(q.feed(press, 2000, false) == IrPresses::Press);  // let go, pressed again
  IrPresses z;
  CHECK(z.feed(held, 0, true) == IrPresses::Nothing);  // a repeat with no press before it

  // A button with a hold action: a short press is a tap once it's let go; a long one is a hold
  // (once), and no tap after it.
  IrPresses h;
  CHECK(h.feed(press, 0, false, 450, 150, 200, 1500) == IrPresses::Nothing);
  CHECK(h.tick(100) == IrPresses::Nothing);                 // still down (no frame for under 200 ms)
  CHECK(h.feed(held, 108, false, 450, 150, 200, 1500) == IrPresses::Nothing);
  CHECK(h.tick(250) == IrPresses::Nothing);
  CHECK(h.tick(400) == IrPresses::Tap);                     // let go: the tap
  CHECK(h.tick(500) == IrPresses::Nothing);                 // only once
  int holds = 0, taps = 0;
  CHECK(h.feed(press, 1000, true, 450, 150, 200, 1500) == IrPresses::Nothing);
  for (uint32_t u = 1108; u < 3200; u += 108) {             // held for 2.2 s
    auto k = h.feed(held, u, true, 450, 150, 200, 1500);
    holds += k == IrPresses::Hold;
    CHECK(k != IrPresses::Repeat);                          // a hold-able button doesn't step
    taps += h.tick(u + 50) == IrPresses::Tap;
  }
  for (uint32_t u = 3200; u < 4000; u += 50) taps += h.tick(u) == IrPresses::Tap;
  CHECK(holds == 1 && taps == 0);
  CHECK(h.feed(press, 5000, false) == IrPresses::Press);    // no hold action: acts at once again
  CHECK(h.tick(6000) == IrPresses::Nothing);
}

static void testTuner() {
  // Units: kHz on AM/SW, 10 kHz on FM; clamped to the receiver's range.
  CHECK(tunerUnits(Band::FM, 97300) == 9730 && tunerKhz(Band::FM, 9730) == 97300);
  CHECK(tunerUnits(Band::AM, 780) == 780 && tunerUnits(Band::AM, 100) == 520 && tunerUnits(Band::SW, 20000) == 15500);
  CHECK(tunerUnits(Band::FM, 108000) == 10800 && tunerRange(Band::FM).fm && !tunerRange(Band::SW).fm);
  // Every dial frequency lands inside the receiver's range.
  for (int b = 0; b < 3; b++) {
    Band band = (Band)b;
    TunerRange r = tunerRange(band);
    CHECK(tunerUnits(band, bandInfo(band).minKhz) >= r.from && tunerUnits(band, bandInfo(band).maxKhz) <= r.to);
  }
  // Path: no receiver → streams; a receiver band → over the air; streams fall back when offline.
  CHECK(radioPath(false, true, true) == RadioPath::Stream && radioPath(false, false, false) == RadioPath::Stream);
  CHECK(radioPath(true, true, true) == RadioPath::Receiver && radioPath(true, false, true) == RadioPath::Stream);
  CHECK(radioPath(true, false, false) == RadioPath::Receiver);
  // On a station or noise
  CHECK(tunerOnStation(Band::FM, 40, 20) && !tunerOnStation(Band::FM, 12, 3) && !tunerOnStation(Band::FM, 40, 4));
  CHECK(tunerOnStation(Band::SW, 18, 6) && !tunerOnStation(Band::AM, 18, 6));
  CHECK(tunerBars(Band::FM, 5, 0) == 0 && tunerBars(Band::FM, 10, 4) == 1 && tunerBars(Band::FM, 22, 9) == 2 && tunerBars(Band::FM, 60, 30) == 4);
  // RDS text
  CHECK(cleanRds("  WXRT  ", 8) == "WXRT" && cleanRds("KEXP\x01\x02 90.3", 16) == "KEXP 90.3" && cleanRds("", 8).empty() && cleanRds(nullptr, 8).empty());
  CHECK(cleanRds("ABCDEFGHIJ", 8) == "ABCDEFGH" && cleanRds("a  <b>  c", 16) == "a b> c");
  {
    const char blanks[8] = {' ', ' ', ' ', '', ' ', ' ', ' ', ' '};  // no NUL: stops at 8
    const char ps[8] = {' ', 'K', 'E', 'X', 'P', ' ', ' ', ' '};
    CHECK(cleanRds(blanks, sizeof blanks).empty() && cleanRds(ps, sizeof ps) == "KEXP");
  }
  // Scan plans: whole band on AM/FM, broadcast segments on shortwave.
  auto fm = scanPlan(Band::FM), am = scanPlan(Band::AM), sw = scanPlan(Band::SW);
  CHECK(fm.size() == 201 && fm.front() == 88000 && fm.back() == 108000);
  CHECK(am.size() == 116 && am.front() == 550 && am.back() == 1700);
  CHECK(sw.size() < 400 && sw.front() == 9400 && sw.back() == 15500);
  for (uint32_t k : sw) CHECK(k >= bandInfo(Band::SW).minKhz && k <= bandInfo(Band::SW).maxKhz);
  // Peaks: a strong FM station spilling onto both sides counts once, at its strongest; noise is dropped;
  // two separate stations stay two.
  std::vector<ScanHit> r = {{97100, 10, 2}, {97200, 30, 10}, {97300, 52, 28}, {97400, 31, 11}, {97500, 12, 3},
                            {101100, 40, 22}, {104500, 18, 9}};
  auto pk = scanPeaks(Band::FM, r);
  CHECK(pk.size() == 2 && pk[0].khz == 97300 && pk[0].rssi == 52 && pk[1].khz == 101100);
  // AM stations 20 kHz apart both stay; next-door channels merge.
  std::vector<ScanHit> a2 = {{780, 50, 20}, {790, 30, 8}, {810, 45, 18}};
  auto pa = scanPeaks(Band::AM, a2);
  CHECK(pa.size() == 2 && pa[0].khz == 780 && pa[1].khz == 810);
  CHECK(scanPeaks(Band::SW, {}).empty() && scanSettleMs(Band::FM) < scanSettleMs(Band::AM));
}

static void testLocation() {
  double la = 0, lo = 0;
  CHECK(parseCoords("41.8781, -87.6298", la, lo) && fabs(la - 41.8781) < 1e-9 && fabs(lo + 87.6298) < 1e-9);
  CHECK(parseCoords("41.8781 -87.6298", la, lo) && parseCoords(" 41.8,-87.6 ", la, lo));
  CHECK(!parseCoords("41.8781", la, lo) && !parseCoords("Chicago", la, lo) && !parseCoords("95, 10", la, lo) &&
        !parseCoords("10, 200", la, lo) && !parseCoords("0, 0", la, lo) && !parseCoords("41.8, -87.6 x", la, lo));
  CHECK(validCoords(41.88, -87.63) && !validCoords(0, 0) && !validCoords(91, 0));
  // Chicago Loop -> Evanston (~19 km): not a move; Chicago -> Milwaukee (~130 km): a move.
  CHECK(!locationMoved(41.8781, -87.6298, 42.0451, -87.6877));
  CHECK(locationMoved(41.8781, -87.6298, 43.0389, -87.9065));
  CHECK(locationMoved(0, 0, 41.88, -87.63) && !locationMoved(41.88, -87.63, 0, 0));
  CHECK(coordsLabel(41.8781, -87.6298) == "41.88, -87.63");
}

static void testPathSafety() {
  CHECK(plainPath("/api/backup") && plainPath("/display.html") && plainPath("/"));
  CHECK(!plainPath("/api/%62ackup") && !plainPath("//tls/key.pem") && !plainPath("/./accounts.json") &&
        !plainPath("/api/../backup") && !plainPath("/a\\b") && !plainPath("api/x") && !plainPath("") &&
        !plainPath(std::string("/a\nb")) && !plainPath("/api/lib/.hidden"));
  // Members can't reach admin paths by encoding or doubling slashes.
  CHECK(!requestAllowed(Role::Member, "GET", "/api/backup"));
  // Risky admin actions ask for the password again; everyday ones and looking don't.
  CHECK(commandNeedsConfirm("wifiJoin") && !commandNeedsConfirm("wifiScan"));
  CHECK(commandNeedsConfirm("wifiReset") && commandNeedsConfirm("fwInstall") && commandNeedsConfirm("haConfig") && commandNeedsConfirm("haLinks"));
  CHECK(!commandNeedsConfirm("volume") && !commandNeedsConfirm("fwCheck") && !commandNeedsConfirm("") && !commandNeedsConfirm(nullptr));
  CHECK(requestNeedsConfirm("POST", "/api/restore") && requestNeedsConfirm("DELETE", "/api/viscustom") && requestNeedsConfirm("PUT", "/api/tls"));
  CHECK(requestNeedsConfirm("POST", "/api/guestlinks") && requestNeedsConfirm("POST", "/api/update?part=fs") && requestNeedsConfirm("POST", "/api/setup"));
  CHECK(!requestNeedsConfirm("GET", "/api/restore") && !requestNeedsConfirm("GET", "/api/tls") && !requestNeedsConfirm("POST", "/api/stations"));
  CHECK(!requestNeedsConfirm("POST", "/api/controls") && !requestNeedsConfirm(nullptr, "/api/setup"));
  CHECK(requestNeedsConfirm("GET", "/api/backup") && !requestNeedsConfirm("GET", "/api/state"));
  CHECK(requestAllowed(Role::Guest, "GET", "/api/art") && !requestAllowed(Role::Guest, "POST", "/api/art"));
  CHECK(!commandAllowed(Role::Member, "ledLayout") && !commandAllowed(Role::Member, "hasSub") && commandAllowed(Role::Admin, "tvInput"));
  CHECK(!requestAllowed(Role::Member, "POST", "/api/controls") && requestAllowed(Role::Admin, "POST", "/api/controls"));
  CHECK(!requestAllowed(Role::Member, "GET", "/api/%62ackup") && !requestAllowed(Role::Member, "GET", "/api//backup") &&
        !requestAllowed(Role::Member, "POST", "/api/./restore") && !requestAllowed(Role::Admin, "GET", "/api/%62ackup"));
  CHECK(requestAllowed(Role::Member, "GET", "/api/state") && requestAllowed(Role::Admin, "GET", "/api/backup"));
  CHECK(!requestAllowed(Role::Guest, "GET", "/api/lib/%2e%2e/backup") && requestAllowed(Role::Guest, "GET", "/api/lib/browse"));
  // Public files: the app, never the radio's data.
  for (const char* ok : {"/display.html", "/index.html", "/login.js", "/library.js", "/vis-plugins.js", "/qrcode.js",
                         "/icon.svg", "/icon-maskable.svg", "/manifest.json", "/display-manifest.json", "/static.wav", "/announce/am.mp3", "/announce/custom/fm.mp3"})
    CHECK(publicAssetPath(ok));
  for (const char* no : {"/tls/key.pem", "//tls/key.pem", "/accounts.json", "/sessions.json", "/accounts.json.tmp",
                         "/stations.json", "/profiles/p0123abcd.json", "/lightscenes.json", "/local.json", "/setup.html",
                         "/announce/custom/../../tls/key.pem", "/announce/x/y.mp3", "/.js", "/a.b.js", "/tls", "/"})
    CHECK(!publicAssetPath(no));
  CHECK(queryHasKey("/?demo", "demo") && queryHasKey("/x?demo=1", "demo") && queryHasKey("/?a=1&demo", "demo"));
  CHECK(!queryHasKey("/", "demo") && !queryHasKey("/?demos", "demo") && !queryHasKey("/?x=demo", "demo") && !queryHasKey("/demo", "demo"));
  CHECK(validProfileId("p0123abcd") && !validProfileId("p0123ABCD") && !validProfileId("../x") && !validProfileId("p0123abc"));
  CHECK(validPin("1234") && validPin("12345678") && !validPin("123") && !validPin("123456789") && !validPin("12a4") && !validPin(""));
  CHECK(validHexColor("#e8a33c") && validHexColor("#E8A33C") && !validHexColor("#\"><svg") && !validHexColor("red") &&
        !validHexColor("#e8a33"));
  CHECK(sameOrigin("", "music.local") && sameOrigin("https://music.local", "music.local") &&
        sameOrigin("https://MUSIC.local", "music.local") && sameOrigin("https://192.168.1.20", "192.168.1.20"));
  CHECK(!sameOrigin("https://evil.example", "music.local") && !sameOrigin("http://music.local", "music.local") &&
        !sameOrigin("https://music.local.evil", "music.local") && !sameOrigin("https://music.local", ""));
  // A link on another site to /api/lib/addserver?addr=... must not run with the owner's cookie.
  CHECK(crossSiteApiRequest("cross-site", "navigate") && crossSiteApiRequest("same-site", "cors") &&
        crossSiteApiRequest("none", "navigate") && crossSiteApiRequest("", "navigate"));
  CHECK(!crossSiteApiRequest("same-origin", "cors") && !crossSiteApiRequest("same-origin", "same-origin") &&
        !crossSiteApiRequest("", ""));
  // Guests: the library and station list, never adding or removing library servers.
  CHECK(requestAllowed(Role::Guest, "GET", "/api/lib/browse") && !requestAllowed(Role::Guest, "GET", "/api/lib/addserver") &&
        !requestAllowed(Role::Guest, "GET", "/api/lib/rmserver") && !requestAllowed(Role::Member, "GET", "/api/lib/addserver"));
  // Named guest links (their codes) are for admins only.
  CHECK(!requestAllowed(Role::Member, "GET", "/api/guestlinks") && !requestAllowed(Role::Guest, "GET", "/api/guestlinks") &&
        requestAllowed(Role::Admin, "POST", "/api/guestlinks"));
}

static void testUpnpHostile() {
  // An unclosed <res> used to loop forever; now it just stops.
  auto v = parseDidl("<DIDL-Lite><item id=\"1\"><dc:title>A</dc:title><res protocolInfo=\"http-get:*:audio/mpeg:*\">http://x/a.mp3"
                     "<res>broken</item></DIDL-Lite>");
  CHECK(v.size() <= 1);
  auto w = parseDidl("<DIDL-Lite><item id=\"2\"><dc:title>B</dc:title><res protocolInfo=\"x\"</item></DIDL-Lite>");
  CHECK(w.size() <= 1);
  // A title can't add playlist lines.
  LibEntry e;
  e.title = "Song\nhttp://evil/x.mp3";
  e.artist = "Me\r";
  e.url = "http://srv/song.mp3";
  LibEntry bad;
  bad.title = "x";
  bad.url = "http://srv/a.mp3\nhttp://evil/b.mp3";
  std::string m = makeM3u({e, bad}, 0);
  CHECK(m.find("\nhttp://evil") == std::string::npos && m.find("http://srv/song.mp3\n") != std::string::npos);
  size_t lines = 0;
  for (char c : m) lines += c == '\n';
  CHECK(lines == 3);  // #EXTM3U, #EXTINF, the one good URL
}

static void testVoice() {
  CHECK(voiceCommandAllowed("power") && voiceCommandAllowed("tune") && voiceCommandAllowed("playInternet"));
  CHECK(voiceCommandAllowed("backLight") && voiceCommandAllowed("backBright") && voiceCommandAllowed("floorLight") &&
        voiceCommandAllowed("floorBright") && !voiceCommandAllowed("floorLook") && !voiceCommandAllowed("backLook") && !voiceCommandAllowed("ledLayout"));
  CHECK(!voiceCommandAllowed("wifiReset") && !voiceCommandAllowed("fwInstall") && !voiceCommandAllowed("guest") &&
        !voiceCommandAllowed("setHostName") && !voiceCommandAllowed("") && !voiceCommandAllowed(nullptr));
  CHECK(validVoiceName("Shantyman") && validVoiceName("Living room radio") && validVoiceName("Ryan's Shantyman"));
  CHECK(!validVoiceName("") && !validVoiceName(" Shantyman") && !validVoiceName("Phil<co>") && !validVoiceName("   ") &&
        !validVoiceName(std::string(31, 'a')));
}

static void testDevicesAndRollback() {
  CHECK(deviceName("Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Mobile/15E148 Safari/604.1") == "Safari on iPhone");
  CHECK(deviceName("Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Mobile Safari/537.36") == "Chrome on Android");
  CHECK(deviceName("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Safari/537.36 Edg/120.0") == "Edge on Windows");
  CHECK(deviceName("Mozilla/5.0 (Macintosh; Intel Mac OS X 14.1; rv:121.0) Gecko/20100101 Firefox/121.0") == "Firefox on Mac");
  CHECK(deviceName("curl/8.4.0") == "curl" && deviceName("") == "Unknown device");
  CHECK(!shouldRollBack(false, 9) && !shouldRollBack(true, 3) && shouldRollBack(true, 4));
}

static void testAcme() {
  CHECK(hex(sha256Raw("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(hex(sha256Raw("")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(hex(sha256Raw("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  CHECK(hex(sha256Raw(std::string(1000, 'a'))) == "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3");
  CHECK(b64url("") == "" && b64url("f") == "Zg" && b64url("fo") == "Zm8" && b64url("foo") == "Zm9v");
  const uint8_t fb[] = {0xfb, 0xff};
  CHECK(b64url(fb, 2) == "-_8");
  uint8_t x[32], y[32];
  for (int i = 0; i < 32; i++) { x[i] = i + 1; y[i] = i + 33; }
  CHECK(ecJwk(x, y).rfind("{\"crv\":\"P-256\",\"kty\":\"EC\",\"x\":\"", 0) == 0);
  CHECK(jwkThumbprint(x, y) == "t1ZI8tOt77KZ9YepYcUiqtqXcpIYInMJhkFb6casAFo");
  CHECK(dns01Value("tok123", jwkThumbprint(x, y)) == "_vNaR7DvKr6dbme6tsqNtu4pkcwz6gHOk5jZiUFfbtM");
  CHECK(dns01Value("a", "b").size() == 43);
  // DER: r with a sign byte (33 bytes), s short (31 bytes)
  std::vector<uint8_t> der = {0x30, 0, 0x02, 33, 0x00};
  for (int i = 0; i < 32; i++) der.push_back(0x80 + i);
  der.push_back(0x02); der.push_back(31);
  for (int i = 0; i < 31; i++) der.push_back(i + 1);
  der[1] = (uint8_t)(der.size() - 2);
  uint8_t raw[64];
  CHECK(derSigToRaw(der.data(), der.size(), raw));
  CHECK(raw[0] == 0x80 && raw[31] == 0x80 + 31 && raw[32] == 0 && raw[33] == 1 && raw[63] == 31);
  der[1]++;
  CHECK(!derSigToRaw(der.data(), der.size(), raw));
  CHECK(challengeName("music.example.com") == "_acme-challenge.music.example.com");
  auto z = zoneCandidates("_acme-challenge.music.example.co.uk");
  CHECK(z.size() == 4 && z[0] == "_acme-challenge.music.example.co.uk" && z[3] == "co.uk");
  CHECK(zoneCandidates("example.com").size() == 1 && zoneCandidates("com").empty());
  CHECK(validCertDomain("music.example.com") && !validCertDomain("music.local") && !validCertDomain("*.example.com"));
  CHECK(!validCertDomain("music") && !validCertDomain("a..b") && !validCertDomain("-a.com") && !validCertDomain("a-.com"));
  CHECK(renewDue(false, 80) && renewDue(true, 30) && !renewDue(true, 31));
  CHECK(retryHours(1) == 1 && retryHours(2) == 4 && retryHours(5) == 24);
}

#include <cstring>

#include "checksum.h"
static void testChecksum() {
  const std::string hex = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";  // sha256("test")
  uint8_t h[32], want[32];
  shantyman::sha256((const uint8_t*)"test", 4, want);
  CHECK(shantyman::parseSha256(hex + "  firmware.bin\n", h) && !memcmp(h, want, 32));
  CHECK(shantyman::parseSha256("sha256:" + hex, h) && !memcmp(h, want, 32));
  CHECK(shantyman::hex32(want) == hex);
  std::string upper = hex;
  for (char& c : upper) c = (char)toupper(c);
  CHECK(shantyman::parseSha256(upper, h) && !memcmp(h, want, 32));
  CHECK(!shantyman::parseSha256("", h));
  CHECK(!shantyman::parseSha256(hex.substr(0, 63), h));              // too short
  CHECK(!shantyman::parseSha256(hex + "0", h));                       // too long
  CHECK(!shantyman::parseSha256("<html>Not Found</html>", h));
}

static void testListLine() {
  shantyman::FccRecord r;
  CHECK(shantyman::parseListLine("FM|97700|BBC R2|BBC Radio 2|Wrotham|UK|51.31830|0.30690|250|Unlimited", r));
  CHECK(r.band == shantyman::Band::FM && r.khz == 97700 && r.call == "BBC R2" && r.name == "BBC Radio 2");
  CHECK(r.status == "LIC" && r.service == "FM" && r.hasPos && r.kw == 250.0f && r.city == "Wrotham");
  CHECK(shantyman::parseListLine("AM|1010|CFRB||Toronto|ON|43.50472|-79.63028|50|Unlimited\r", r));
  CHECK(r.band == shantyman::Band::AM && r.call == "CFRB" && r.name.empty() && r.hours == "Unlimited");
  CHECK(shantyman::parseListLine("AM|1550|CJBC||Toronto|ON|43.5|-79.6|0.25|Daytime", r) && r.hours == "Daytime");
  CHECK(shantyman::parseListLine("FM|101100||Radio X|London|GB|51.5|-0.1|0|Unlimited", r) && r.call == "Radio X");
  CHECK(!shantyman::parseListLine("FM|80000|JOAK|NHK|Tokyo|JP|35.6|139.7|10|Unlimited", r));  // off the dial
  CHECK(!shantyman::parseListLine("SW|9500|X|X|X|X|1|1|1|Unlimited", r));
  CHECK(!shantyman::parseListLine("FM|97700|X|X|X|X|0|0|1|Unlimited", r));                    // no position
  CHECK(!shantyman::parseListLine("FM|97700|X|X|X|X|91|0|1|Unlimited", r));
  CHECK(!shantyman::parseListLine("FM|977x0|X|X|X|X|51|0|1|Unlimited", r));
  CHECK(!shantyman::parseListLine("FM|97700|X|X|X|X|51|0|1", r));                              // short
  CHECK(shantyman::parseListLine("FM|97700|X|X|X|X|51|0|1|Unlimited|960e57c5-0601-11e8-ae97-52543be04c81", r) &&
        r.rb == "960e57c5-0601-11e8-ae97-52543be04c81");
  CHECK(shantyman::parseListLine("FM|97700|X|X|X|X|51|0|1|Unlimited|not-an-id", r) && r.rb.empty());
  CHECK(shantyman::parseListLine("FM|97700|X|X|X|X|51|0|1|Unlimited||news,talk", r) && r.rb.empty() && r.types == "news,talk");
  CHECK(shantyman::parseListLine("FM|97700|X|X|X|X|51|0|1|Unlimited||<b>", r) && r.types.empty());
  CHECK(!shantyman::parseListLine("FM|97700|X|X|X|X|51|0|1|Unlimited|a|b|c", r));
  CHECK(!shantyman::parseListLine("FM|97700|||X|X|51|0|1|Unlimited", r));                      // no name at all
  CHECK(!shantyman::parseListLine("<html>", r) && !shantyman::parseListLine("", r));
  // Ranked like FCC records.
  std::vector<shantyman::FccRecord> recs(2);
  CHECK(shantyman::parseListLine("FM|97700|A|Station A|X|X|51.0|0.0|50|Unlimited", recs[0]));
  CHECK(shantyman::parseListLine("FM|97700|B|Station B|X|X|51.5|0.0|50|Unlimited", recs[1]));
  auto g = shantyman::pickLocal(recs, 51.0, 0.0, 120, 150);
  CHECK(g.size() == 1 && g[0].picks.size() == 2 && g[0].picks[0].call == "A" && g[0].picks[0].name == "Station A");
  // A station whose stream is known plays before a stronger one without.
  CHECK(shantyman::parseListLine("FM|97700|B|Station B|X|X|51.5|0.0|50|Unlimited|960e57c5-0601-11e8-ae97-52543be04c81", recs[1]));
  g = shantyman::pickLocal(recs, 51.0, 0.0, 120, 150);
  CHECK(g[0].picks[0].call == "B" && !g[0].picks[0].rb.empty());
}

#include "tiles.h"
static void testTiles() {
  using shantyman::TileRef;
  auto has = [](const std::vector<TileRef>& v, int la, int lo) {
    for (const auto& t : v)
      if (t.lat == la && t.lon == lo) return true;
    return false;
  };
  // Southern Oklahoma with 150 km: its own tile and the neighbours it reaches, nothing far away.
  auto v = shantyman::tilesAround(34.33, -96.47, 150);
  CHECK(has(v, 34, -98) && has(v, 32, -98) && has(v, 34, -96) && has(v, 32, -96));
  CHECK(!has(v, 30, -98) && !has(v, 38, -98) && v.size() <= 9);
  CHECK(shantyman::tileKey({34, -88}) == "34_-88" && shantyman::blockKey({34, -88}) == "30_-90");
  CHECK(shantyman::blockKey({-34, 150}) == "-40_150" && shantyman::tileKey({-34, 150}) == "-34_150");
  // Negative coordinates round down, as Python's math.floor does.
  v = shantyman::tilesAround(-33.87, 151.21, 10);  // Sydney
  CHECK(v.size() == 1 && v[0].lat == -34 && v[0].lon == 150);
  // A small range in the middle of a tile needs only that tile; a big one needs more.
  CHECK(shantyman::tilesAround(35.0, -87.0, 20).size() == 1);
  CHECK(shantyman::tilesAround(35.0, -87.0, 300).size() >= 9);
  // Across the date line (Fiji) and near the pole: wrapped, no duplicates, no crash.
  v = shantyman::tilesAround(-17.7, 179.5, 150);
  CHECK(has(v, -18, 178) && has(v, -18, -180));
  CHECK(shantyman::clampRangeKm(0) == 120 && shantyman::clampRangeKm(5) == 30 && shantyman::clampRangeKm(999) == 300 &&
        shantyman::clampRangeKm(80) == 80);
  v = shantyman::tilesAround(89.5, 0, 100);
  CHECK(!v.empty() && v.size() <= 180);
}

static void testLibraryUrls() {
  using namespace shantyman;
  CHECK(urlHost("http://192.168.1.20:32469/desc.xml") == "192.168.1.20");
  CHECK(urlHost("HTTP://User:pw@NAS.local:8200/x") == "nas.local" && urlHost("ftp://x/y").empty() && urlHost("nope").empty());
  CHECK(libraryUrlsSafe("http://192.168.1.20:32469/d.xml", "http://192.168.1.20:32469/ContentDirectory/control"));
  CHECK(libraryUrlsSafe("http://nas.local:8200/rootDesc.xml", "http://NAS.local:8200/ctl/ContentDir"));
  CHECK(!libraryUrlsSafe("http://192.168.1.20/d.xml", "http://192.168.1.99/ctl"));         // another host
  CHECK(!libraryUrlsSafe("http://127.0.0.1/d.xml", "http://127.0.0.1/api/backup"));        // the radio itself
  CHECK(!libraryUrlsSafe("http://localhost:80/d.xml", "http://localhost/ctl"));
  CHECK(!libraryUrlsSafe("http://192.168.1.20/d.xml", "file:///etc/passwd"));
}

#include "cast.h"
#include "link_proto.h"
static void testCast() {
  using shantyman::Cast;
  using shantyman::castKind;
  CHECK(castKind(10, "") == Cast::None && castKind(12, "") == Cast::None);  // the radio's own stream URLs
  CHECK(castKind(40, "") == Cast::None && castKind(41, "") == Cast::None && castKind(0, "") == Cast::None);
  CHECK(castKind(1, "") == Cast::AirPlay && castKind(31, "") == Cast::Spotify && castKind(32, "") == Cast::Tidal);
  CHECK(castKind(99, "") == Cast::Multiroom && castKind(2, "") == Cast::Dlna && castKind(36, "") == Cast::App);
  CHECK(castKind(10, "Chromecast") == Cast::GoogleCast && castKind(10, "Amazon Music") == Cast::Alexa);  // vendor wins
  CHECK(!shantyman::commandAllowed(shantyman::Role::Member, "castConfig") && !shantyman::commandAllowed(shantyman::Role::Member, "wiimName") &&
        shantyman::commandAllowed(shantyman::Role::Admin, "castConfig"));
  CHECK(std::string(shantyman::castLabel(Cast::GoogleCast)) == "Google Cast" && std::string(shantyman::castLabel(Cast::None)).empty());
}

#include "holidays.h"
#include "wx_alerts.h"
static void testHolidays() {
  shantyman::HolidaySeason s;
  CHECK(shantyman::holidaySeason("christmas", s) && shantyman::inSeason(s, 12, 24) && !shantyman::inSeason(s, 7, 4));
  CHECK(shantyman::holidaySeason("new-year", s) && shantyman::inSeason(s, 12, 31) && shantyman::inSeason(s, 1, 1) && !shantyman::inSeason(s, 1, 3));
  CHECK(shantyman::holidaySeason("fireworks", s) && shantyman::inSeason(s, 7, 4));
  CHECK(!shantyman::holidaySeason("party", s) && !shantyman::holidaySeason(nullptr, s));
}


static void testGuestCodes() {
  using shantyman::GuestCodes;
  const uint32_t T = 1800000000, H = 3600;
  GuestCodes g;
  // A new code each time, good for 24 h from issue.
  auto a = g.issue("c:a", "aaaaaaaaaaaaaa", "alex", T, 100, 24);
  auto b = g.issue("c:b", "bbbbbbbbbbbbbb", "alex", T + 60, 160, 24);
  CHECK(a.id != b.id && g.list.size() == 2);
  CHECK(g.match("aaaaaaaaaaaaaa", T + 23 * H, 0, 24) == "c:a");
  CHECK(g.match("aaaaaaaaaaaaaa", T + 24 * H, 0, 24).empty());  // ran out
  CHECK(g.match("aaaaaaaaaaaa", T, 0, 24).empty());              // wrong key
  CHECK(g.match("short", T, 0, 24).empty());
  CHECK(GuestCodes::expires(g.list[0], 24) == T + 24 * H);
  // Shortening the setting moves every code's end.
  CHECK(g.match("aaaaaaaaaaaaaa", T + 5 * H, 0, 4).empty());
  // Prune drops the ones that ran out and returns their ids.
  auto gone = g.prune(T + 24 * H + 30, 0, 24);
  CHECK(gone.size() == 1 && gone[0] == "c:a" && g.list.size() == 1);
  // Permanent: no end, and the QR keeps showing the newest code.
  CHECK(g.match("bbbbbbbbbbbbbb", T + 1000 * H, 0, 0) == "c:b");
  CHECK(g.issue("c:c", "cccccccccccccc", "x", T + 2 * H, 0, 0).id == "c:b" && g.list.size() == 1);
  CHECK(GuestCodes::expires(g.list[0], 0) == 0 && g.prune(T + 9999 * H, 0, 0).empty());
  // Switching back to a limit counts from the original issue time.
  CHECK(g.prune(T + 9999 * H, 0, 24).size() == 1 && g.list.empty());
  // No clock: counts from start-up, then gets a real date once the clock is set.
  GuestCodes n;
  n.issue("c:n", "nnnnnnnnnnnnnn", "", 0, 500, 1);
  CHECK(n.list[0].issued == 0 && n.list[0].up == 500);
  CHECK(n.match("nnnnnnnnnnnnnn", 0, 500 + H - 1, 1) == "c:n");
  CHECK(n.match("nnnnnnnnnnnnnn", 0, 500 + H, 1).empty());
  CHECK(GuestCodes::left(n.list[0], 600, 1) == H - 100);
  CHECK(n.date(T, 800) && n.list[0].issued == T - 300 && n.list[0].up == 0);
  CHECK(!n.date(T, 900));  // only once
  // A dated code with the clock gone again (after a restart) stays until the clock is back.
  CHECK(n.match("nnnnnnnnnnnnnn", 0, 5, 1) == "c:n");
  // The cap: the oldest goes.
  GuestCodes m;
  std::vector<std::string> dropped;
  for (int i = 0; i < 52; i++) m.issue("c:" + std::to_string(i), "k" + std::to_string(1000000000000 + i), "", T, 0, 24, &dropped);
  CHECK(m.list.size() == GuestCodes::MAX && m.list.front().id == "c:2");
  CHECK(dropped.size() == 2 && dropped[0] == "c:0" && dropped[1] == "c:1");
  // Cancel one, clear all.
  CHECK(m.remove("c:10") && !m.remove("c:10") && !m.find("c:10") && m.find("c:11"));
  CHECK(m.clear().size() == GuestCodes::MAX - 1 && m.list.empty());
}


static void testWxAlerts() {
  using namespace shantyman;
  CHECK(wxKind("Tornado Warning") == WxKind::Warning && wxKind("Tornado Watch") == WxKind::Watch);
  CHECK(wxKind("Wind Advisory") == WxKind::Advisory && wxKind("Special Weather Statement") == WxKind::Statement);
  CHECK(wxKind("Flash Flood Emergency") == WxKind::Warning && wxKind("Something Else") == WxKind::Other);
  WxRules r = defaultWxRules();
  // Defaults: warnings sound and flash; watches and advisories only show; life-threatening also wake and break through.
  CHECK(wxActions(r, "Winter Storm Warning") == (WX_SHOW | WX_SOUND | WX_FLASH));
  CHECK(wxActions(r, "Tornado Watch") == WX_SHOW && wxActions(r, "Wind Advisory") == WX_SHOW);
  CHECK(wxActions(r, "tornado warning") & WX_WAKE && wxActions(r, "Tornado Warning") & WX_BREAK);
  // Quiet hours 22:00-07:00: Saturday 23:00 and Sunday 06:00 are quiet; Sunday 08:00 isn't.
  CHECK(wxQuiet(r, 6, 23 * 60) && wxQuiet(r, 0, 6 * 60) && !wxQuiet(r, 0, 8 * 60));
  r.quietDays = 0x3E;  // weeknights only (Mon-Fri start): Saturday 23:00 isn't quiet, Saturday 06:00 (Friday night's) is
  CHECK(!wxQuiet(r, 6, 23 * 60) && wxQuiet(r, 6, 6 * 60));
  r.quietDays = 0x7F;
  // Radio off at 2am: a winter storm warning waits; a tornado warning wakes it.
  WxDecision d = wxDecide(r, "Winter Storm Warning", false, 3, 2 * 60);
  CHECK(d.show && !d.sound && !d.wake && d.flash);
  d = wxDecide(r, "Tornado Warning", false, 3, 2 * 60);
  CHECK(d.sound && d.wake && d.flash);
  // Radio on at 2am: someone's listening, so the warning sounds (unless quietWhenOn); never "wakes".
  d = wxDecide(r, "Winter Storm Warning", true, 3, 2 * 60);
  CHECK(d.sound && !d.wake);
  r.quietWhenOn = true;
  CHECK(!wxDecide(r, "Winter Storm Warning", true, 3, 2 * 60).sound);
  // Daytime, radio off: a warning sounds (powers up just for it) but doesn't wake.
  d = wxDecide(r, "Winter Storm Warning", false, 3, 14 * 60);
  CHECK(d.sound && !d.wake);
  // An override: watches of tornadoes sound too.
  r.byEvent.push_back({"Tornado Watch", WX_SOUND});
  CHECK(wxDecide(r, "Tornado Watch", true, 3, 14 * 60).sound && !wxDecide(r, "Tornado Watch", true, 3, 14 * 60).flash);
  // The on-air alert tone (a weather-band receiver): wakes and breaks through by default.
  CHECK(wxDecideActs(r, r.onAir, false, 3, 2 * 60).wake && wxDecideActs(r, WX_SHOW | WX_SOUND, false, 3, 2 * 60).sound == false);
  r.on = false;
  CHECK(!wxDecide(r, "Tornado Warning", false, 3, 14 * 60).sound);
  CHECK(std::string(wxClip("Tornado Warning")) == "wx-tornado-warning" && std::string(wxClip("Dense Fog Advisory")) == "wx-alert");
  CHECK(std::string(sameEvent("TOR")) == "Tornado Warning" && sameEvent("XYZ") == nullptr);
  CHECK(wxClipIds().size() > 10 && std::string(wxClipIds()[0]) == "wx-alert");
  CHECK(wxParseTime("2026-12-06T18:00:00-06:00") == wxParseTime("2026-12-07T00:00:00Z") && wxParseTime("2026-12-07T00:00:00Z") == 1796601600);
  CHECK(wxParseTime("1970-01-01T00:00:00+00:00") == 0 && wxParseTime("nonsense") == 0 && wxParseTime("2026-12-06T18:00:00.5-06:00") == 1796601600);
}


static void testRdsAndWeatherBand() {
  using namespace shantyman;
  std::string a, t;
  CHECK(splitRadioText("Now Playing: Glenn Miller - In the Mood", a, t) && a == "Glenn Miller" && t == "In the Mood");
  CHECK(splitRadioText("In the Mood by Glenn Miller", a, t) && a == "Glenn Miller" && t == "In the Mood");
  CHECK(!splitRadioText("Call 555-1234 for tickets", a, t) && !splitRadioText("WWOZ www.wwoz.org", a, t));
  CHECK(!splitRadioText("Oklahoma's Soft Rock", a, t) && a.empty());
  CHECK(std::string(rdsPtyName(6, true)) == "Classic Rock" && std::string(rdsPtyName(6, false)) == "Drama" && std::string(rdsPtyName(0, true)).empty());
  CHECK(wbChannelKhz(1) == 162400 && wbChannelKhz(7) == 162550 && wbChannelKhz(8) == 0);
  CHECK(wbUnits(162400) == 64960 && wbUnits(162550) == 65020);
}


#include "same_decoder.h"
// AFSK as a NOAA transmitter sends it: preamble, header, three bursts a second apart.
static void sameAfsk(std::vector<int16_t>& out, float fs, const std::string& text, unsigned& seed, float rateErr) {
  std::string b(16, (char)0xAB);
  b += text;
  const float spb = fs / (520.83f * rateErr);
  double ph = 0;
  size_t start = out.size(), bit = 0;
  for (unsigned char c : b)
    for (int k = 0; k < 8; k++, bit++) {
      float f = ((c >> k) & 1) ? 2083.3f : 1562.5f;
      size_t end = start + (size_t)((bit + 1) * spb);
      while (out.size() < end) {
        seed = seed * 1103515245u + 12345u;
        float noise = ((int)((seed >> 16) & 0x7FFF) - 16384) * 0.25f;
        out.push_back((int16_t)(9000 * std::sin(ph) + noise));
        ph += 6.283185307 * f / fs;
      }
    }
}
static void sameGap(std::vector<int16_t>& out, float fs, float secs, unsigned& seed) {
  for (int i = 0; i < (int)(fs * secs); i++) {
    seed = seed * 1103515245u + 12345u;
    out.push_back((int16_t)(((int)((seed >> 16) & 0x7FFF) - 16384) / 3));
  }
}

static void testSame() {
  using namespace shantyman;
  SameMessage m;
  CHECK(parseSame("ZCZC-WXR-TOR-040109-040027+0045-3401530-KOUN/NWS-", m) && !m.eom && m.org == "WXR" && m.event == "TOR");
  CHECK(m.locations.size() == 2 && m.locations[1] == "040027" && m.purgeMinutes == 45 && m.issueDay == 340 && m.issueHour == 15 && m.issueMinute == 30 && m.sender == "KOUN/NWS");
  CHECK(parseSame("NNNN", m) && m.eom);
  CHECK(!parseSame("ZCZC-WXR-TOR-0010+0045-3401530-KOUN/NWS-", m));
  CHECK(!parseSame("ZCZC-WXR-TOR-040109+0045-3401530-", m) && !parseSame("ZCZC-wxr-TOR-040109+0045-3401530-KOUN-", m));
  CHECK(!parseSame("ZCZC-WXR-TOR-040109+0075-3401530-KOUN/NWS-", m));
  CHECK(std::string(sameEvent("TOR")) == "Tornado Warning");

  CHECK(sameCovers({"040109"}, {"040109"}) && sameCovers({"040109"}, {"40109"}) && sameCovers({"040000"}, {"040109"}));
  CHECK(sameCovers({"240109"}, {"040109"}) && sameCovers({"040109"}, {"340109"}) && !sameCovers({"240109"}, {"340109"}));
  CHECK(!sameCovers({"040027"}, {"040109"}) && !sameCovers({"048109"}, {"040109"}) && sameCovers({"048109"}, {}));
  CHECK(sameFromNwsZone("OKC109") == "040109" && sameFromNwsZone("https://api.weather.gov/zones/county/TXC453") == "048453");
  CHECK(sameFromNwsZone("OKZ025").empty() && sameFromNwsZone("XXC001").empty());

  const std::string hdr = "ZCZC-WXR-SVR-040109-040027+0100-3401842-KOUN/NWS-";
  for (float fs : {16000.0f, 22050.0f})
    for (float err : {1.0f, 1.004f, 0.996f}) {
      unsigned seed = 7;
      std::vector<int16_t> a;
      sameGap(a, fs, 0.4f, seed);
      for (int i = 0; i < 3; i++) sameAfsk(a, fs, hdr, seed, err), sameGap(a, fs, 1.0f, seed);
      sameGap(a, fs, 3.0f, seed);
      for (int i = 0; i < 3; i++) sameAfsk(a, fs, "NNNN", seed, err), sameGap(a, fs, 1.0f, seed);
      SameDemod d(fs);
      SameVoter v;
      std::vector<SameMessage> got;
      int bursts = 0;
      for (size_t i = 0; i < a.size(); i += 256) {
        d.push(&a[i], std::min<size_t>(256, a.size() - i));
        uint32_t ms = (uint32_t)(i * 1000.0 / fs);
        std::string t;
        while (d.pop(t)) v.burst(t, ms), bursts++;
        SameMessage x;
        if (v.take(x, ms)) got.push_back(x);
      }
      CHECK(bursts == 6);
      CHECK(got.size() == 2 && got[0].event == "SVR" && got[0].locations.size() == 2 && got[0].sender == "KOUN/NWS" && got[1].eom);
    }

  // One copy garbled: the other two agree. All three different: character by character.
  SameVoter v;
  std::string bad = hdr;
  bad[10] = 'X';
  v.burst(bad, 0), v.burst(hdr, 1000);
  CHECK(!v.take(m, 1500));
  v.burst(hdr, 2000);
  CHECK(v.take(m, 2000) && m.event == "SVR");
  v.burst(hdr, 3000);  // a late copy of the same message: nothing new
  CHECK(!v.take(m, 9000));
  std::string b1 = hdr, b2 = hdr, b3 = hdr;
  b1[9] = 'Q', b2[20] = '9', b3[40] = 'Z';
  v.burst(b1, 20000), v.burst(b2, 21000), v.burst(b3, 22000);
  CHECK(v.take(m, 22000) && m.event == "SVR" && m.locations[1] == "040027");
  // 2026-12-06 is day 340
  CHECK(parseSame(hdr, m) && sameIssued(m, 1796515200 + 3600) == 1796515200 + 18 * 3600 + 42 * 60);
  m.issueDay = 365, m.issueHour = 23, m.issueMinute = 50;
  CHECK(sameIssued(m, 1798761600 + 300) == 1798761600 - 600);  // just after New Year: last year's
  WxRules r;
  CHECK(wxSameCodes(r, "040109") == std::vector<std::string>{"040109"} && wxSameCodes(r, "").empty());
  r.sameArea = 1, r.sameCodes = "40109, 040027;x";
  CHECK((wxSameCodes(r, "047001") == std::vector<std::string>{"040109", "040027"}));
  r.sameCodes = "";
  CHECK(wxSameCodes(r, "047001") == std::vector<std::string>{"047001"});
  r.sameArea = 2;
  CHECK(wxSameCodes(r, "047001").empty());
  CHECK(sameIsTest("RWT") && !sameIsTest("TOR"));
  {  // tests: their own kind, off the screens unless set
    WxRules t;
    CHECK(wxKind("Required Weekly Test") == WxKind::Test && wxKind(sameEvent("DMO")) == WxKind::Test && wxKind("Test") == WxKind::Test);
    CHECK(wxKind("Contest Advisory") == WxKind::Advisory && std::string(wxKindName(WxKind::Test)) == "test");
    CHECK(wxActions(t, "Required Weekly Test") == 0 && !wxDecide(t, "Required Weekly Test", true, 2, 600).show);
    t.byKind[(int)WxKind::Test] = WX_SHOW | WX_FLASH;
    WxDecision d = wxDecide(t, "Required Monthly Test", false, 2, 600);
    CHECK(d.show && d.flash && !d.sound);
    t.byEvent.push_back({"Required Weekly Test", WX_SOUND});
    d = wxDecide(t, "Required Weekly Test", true, 2, 600);
    CHECK(!d.show && d.sound && wxActions(t, "Tornado Warning") & WX_SHOW);
    CHECK(std::string(wxClip("Required Weekly Test")) == "wx-test" && std::string(sameEvent("NPT")) == "National Periodic Test");
  }
  m.event = "TOR";
  v.burst(bad, 40000);  // a lone copy that parses counts after the wait
  CHECK(!v.take(m, 41000) && v.take(m, 44500) && m.event == "SXR");
}

#include "nbfm.h"
// An FM transmitter on the weather band as the SDR hears it: CU8 IQ, the channel `off` Hz above
// the tuned centre, the audio a function of time (−1..1 = ±5 kHz), with noise.
template <class F>
static void fmIq(std::vector<uint8_t>& out, double rate, double off, double secs, F audio, unsigned& seed, double& ph, double& t) {
  size_t n = (size_t)(rate * secs);
  for (size_t k = 0; k < n; k++, t += 1 / rate) {
    ph += 2 * M_PI * (off + 5000 * audio(t)) / rate;
    seed = seed * 1103515245u + 12345u;
    double ni = (((seed >> 16) & 0x7FFF) / 32768.0 - 0.5) * 30;
    seed = seed * 1103515245u + 12345u;
    double nq = (((seed >> 16) & 0x7FFF) / 32768.0 - 0.5) * 30;
    out.push_back((uint8_t)lround(127.5 + 60 * std::cos(ph) + ni));
    out.push_back((uint8_t)lround(127.5 + 60 * std::sin(ph) + nq));
  }
}
// The AFSK of one SAME burst as audio, from time t0.
struct SameAudio {
  std::string bits;
  double t0;
  double phase = 0, last = 0;
  double operator()(double t) {
    double bt = (t - t0) * 520.83;
    if (bt < 0 || bt >= bits.size()) return 0;
    double f = bits[(size_t)bt] ? 2083.3 : 1562.5;
    phase += 2 * M_PI * f * (t - last);
    last = t;
    return 0.8 * std::sin(phase);
  }
};
static std::string sameBits(const std::string& text) {
  std::string b16(16, (char)0xAB), all = b16 + text, bits;
  for (unsigned char c : all)
    for (int k = 0; k < 8; k++) bits.push_back((c >> k) & 1);
  return bits;
}

static void testNbfm() {
  using namespace shantyman;
  for (uint32_t rate : {256000u, 960000u}) {
    NbfmDemod fm(rate, rate / 4);
    CHECK(fm.ok());
    std::vector<uint8_t> iq;
    unsigned seed = 3;
    double ph = 0, t = 0;
    const std::string hdr = "ZCZC-WXR-TOR-040109+0030-3401842-KOUN/NWS-";
    fmIq(iq, rate, rate / 4, 0.3, [](double) { return 0.0; }, seed, ph, t);
    for (int c = 0; c < 3; c++) {
      SameAudio a{sameBits(hdr), t, 0, t};
      double len = a.bits.size() / 520.83 + 0.2;
      fmIq(iq, rate, rate / 4, len, a, seed, ph, t);
      fmIq(iq, rate, rate / 4, 0.8, [](double) { return 0.0; }, seed, ph, t);
    }
    double toneFrom = t;
    fmIq(iq, rate, rate / 4, 2.0, [](double x) { return 0.8 * std::sin(2 * M_PI * 1050 * x); }, seed, ph, t);
    double toneTo = t;
    // Speech-ish: a wandering mix of tones, not the alert tone.
    fmIq(iq, rate, rate / 4, 2.0, [](double x) { return 0.4 * std::sin(2 * M_PI * (400 + 300 * std::sin(3 * x)) * x) + 0.3 * std::sin(2 * M_PI * 1700 * x); }, seed, ph, t);

    std::vector<int16_t> audio;
    SameDemod d(NbfmDemod::AUDIO_RATE);
    SameVoter v;
    ToneDetector tone(NbfmDemod::AUDIO_RATE, 1050);
    SameMessage got;
    bool gotIt = false, toneSeen = false, toneFalse = false;
    for (size_t k = 0; k < iq.size(); k += 8192) {
      audio.clear();
      fm.push(&iq[k], std::min<size_t>(8192, iq.size() - k), audio);
      d.push(audio.data(), audio.size());
      tone.push(audio.data(), audio.size());
      double now = (k / 2.0) / rate;
      std::string b;
      while (d.pop(b)) v.burst(b, (uint32_t)(now * 1000));
      if (v.take(got, (uint32_t)(now * 1000))) gotIt = true;
      if (tone.on() && now > toneFrom + 0.7 && now < toneTo + 0.2) toneSeen = true;
      if (tone.on() && (now < toneFrom || now > toneTo + 0.5)) toneFalse = true;
    }
    CHECK(gotIt && got.event == "TOR" && got.locations.size() == 1 && got.locations[0] == "040109");
    CHECK(toneSeen && !toneFalse);
    CHECK(fm.channelDb() > fm.inputDb() - 6 && fm.channelDb() < 0);
  }
  CHECK(!NbfmDemod(250000, 62500).ok());
}

static void testPacks() {
  // Library addresses: https on 443 only, a host name, a trailing slash added.
  CHECK(normalizeLibraryUrl("https://scapes.example.app/audio/") == "https://scapes.example.app/audio/");
  CHECK(normalizeLibraryUrl("https://scapes.example.app/audio") == "https://scapes.example.app/audio/");
  CHECK(normalizeLibraryUrl("https://scapes.example.app") == "https://scapes.example.app/");
  CHECK(normalizeLibraryUrl("https://nas.lan:443/packs/") == "https://nas.lan/packs/");
  CHECK(normalizeLibraryUrl("http://scapes.example.app/audio/").empty());   // not https
  CHECK(normalizeLibraryUrl("https://nas.lan:5001/packs/").empty());        // another port
  CHECK(normalizeLibraryUrl("https://nas.lan:80/").empty());
  CHECK(normalizeLibraryUrl("https://user@nas.lan/").empty());              // no user names
  CHECK(normalizeLibraryUrl("https:///audio/").empty());
  CHECK(normalizeLibraryUrl("https://nas.lan/a b/").empty());
  CHECK(normalizeLibraryUrl("https://nas.lan/audio/?x=1").empty());
  CHECK(normalizeLibraryUrl("https://nas.lan/a/../b/").empty());
  CHECK(normalizeLibraryUrl("ftp://nas.lan/").empty() && normalizeLibraryUrl("").empty());
  // Pack ids and file paths from a catalog.
  CHECK(packIdOk("af_sky") && packIdOk("classic-2") && packIdOk("9to5"));
  CHECK(!packIdOk("") && !packIdOk("_x") && !packIdOk("Sky") && !packIdOk("a/b") && !packIdOk("..") &&
        !packIdOk("abcdefghijklmnopqrstuvwxyz0123456"));  // 33 characters
  CHECK(packPathOk("voices/af_sky/am.mp3") && packPathOk("am.mp3") && packPathOk("x/wx-tornado-warning.mp3") &&
        packPathOk("readme.txt") &&
        packPathOk("voices/el_hostess40s/e6fbcbabea39/wx-severe-thunderstorm-warning.mp3"));  // versioned (audio_packs.py)
  CHECK(!packPathOk("/voices/am.mp3") && !packPathOk("voices/../am.mp3") && !packPathOk("voices/.hidden.mp3") &&
        !packPathOk("voices//am.mp3") && !packPathOk("voices/am.exe") && !packPathOk("voices/am") &&
        !packPathOk("voices/a m.mp3") && !packPathOk("voices\am.mp3") && !packPathOk("https://x/am.mp3") &&
        !packPathOk(""));
  CHECK(pathBaseName("voices/af_sky/am.mp3") == "am.mp3" && pathBaseName("am.mp3") == "am.mp3");
  CHECK(sha256HexOk(std::string(64, 'a')) && sha256HexOk(std::string(32, 'F') + std::string(32, '0')));
  CHECK(!sha256HexOk(std::string(63, 'a')) && !sha256HexOk(std::string(64, 'g')));
  CHECK(std::string(packFolder("voice")) == "/voices" && std::string(packFolder("scenes")).empty());
  // Downloads are admins' business; erasing the card asks for the password again.
  CHECK(commandAllowed(Role::Admin, "dlInstall") && !commandAllowed(Role::Member, "dlInstall") &&
        !commandAllowed(Role::Member, "sdFormat") && !commandAllowed(Role::Guest, "dlRemove"));
  CHECK(commandNeedsConfirm("sdFormat") && !commandNeedsConfirm("dlInstall"));
}

// Frequencies read out from recorded units (announce.cpp, tools/gen_elevenlabs.py).
static std::string joined(const std::vector<std::string>& v) {
  std::string s;
  for (auto& x : v) s += (s.empty() ? "" : " ") + x;
  return s;
}
static void testSpokenNumbers() {
  using B = Band;
  CHECK(joined(spokenFrequency(B::FM, 98700)) == "first-98 mid-point last-7 tag-fm");
  CHECK(joined(spokenFrequency(B::FM, 101100)) == "first-1 mid-oh mid-1 mid-point last-1 tag-fm");
  CHECK(joined(spokenFrequency(B::FM, 100300)) == "first-1 mid-hundred mid-point last-3 tag-fm");
  CHECK(joined(spokenFrequency(B::FM, 107900)) == "first-1 mid-oh mid-7 mid-point last-9 tag-fm");
  CHECK(joined(spokenFrequency(B::FM, 98000)) == "last-98 tag-fm");  // .0 isn't said
  CHECK(joined(spokenFrequency(B::FM, 100000)) == "first-1 last-hundred tag-fm");
  CHECK(joined(spokenFrequency(B::FM, 108000)) == "first-1 mid-oh last-8 tag-fm");
  CHECK(joined(spokenFrequency(B::AM, 1440)) == "first-14 last-40 tag-am");
  CHECK(joined(spokenFrequency(B::AM, 700)) == "first-7 last-hundred tag-am");
  CHECK(joined(spokenFrequency(B::AM, 1000)) == "first-1 last-thousand tag-am");
  CHECK(joined(spokenFrequency(B::AM, 880)) == "first-8 last-80 tag-am");
  CHECK(joined(spokenFrequency(B::AM, 1010)) == "first-10 last-10 tag-am");
  CHECK(joined(spokenFrequency(B::AM, 1500)) == "first-15 last-hundred tag-am");
  CHECK(joined(spokenFrequency(B::SW, 9585)) == "first-9 mid-point mid-5 mid-8 last-5 tag-mhz");
  CHECK(joined(spokenFrequency(B::SW, 9580)) == "first-9 mid-point mid-5 last-8 tag-mhz");
  CHECK(joined(spokenFrequency(B::SW, 10005)) == "first-10 mid-point mid-oh mid-oh last-5 tag-mhz");
  CHECK(joined(spokenFrequency(B::SW, 15000)) == "last-15 tag-mhz");
  CHECK(joined(spokenFrequency(B::FM, 50000)) == "last-88 tag-fm");  // off the band: its end
  auto units = frequencyUnits();
  CHECK(units.size() == 77);  // tools/spoken_numbers.py checks the same count
  CHECK(std::is_sorted(units.begin(), units.end()));
  for (auto& u : {"first-98", "mid-oh", "mid-point", "last-7", "last-hundred", "last-thousand", "tag-am", "tag-fm", "tag-mhz"})
    CHECK(std::find(units.begin(), units.end(), u) != units.end());
  CHECK(std::find(units.begin(), units.end(), "first-21") == units.end());  // no band says it
  auto si = unitStandIns("last-7");
  CHECK(si.size() == 2 && si[0] == std::vector<std::string>{"mid-7"} && si[1] == std::vector<std::string>{"first-7"});
  si = unitStandIns("first-98");
  CHECK(si.size() == 3 && si[2] == (std::vector<std::string>{"first-90", "mid-8"}));
  si = unitStandIns("last-98");
  CHECK(si.size() == 3 && si[2] == (std::vector<std::string>{"first-90", "last-8"}));
  CHECK(unitStandIns("first-90").size() == 2 && unitStandIns("tag-fm").empty());
  Band b;
  uint32_t k = 0;
  CHECK(frequencyClipId(B::FM, 98700) == "f-fm-98700" && frequencyClipId(B::SW, 9585) == "f-sw-9585");
  CHECK(parseFrequencyClipId("f-fm-98700", b, k) && b == B::FM && k == 98700);
  CHECK(parseFrequencyClipId("f-am-550", b, k) && b == B::AM && k == 550);
  CHECK(!parseFrequencyClipId("f-fm-200000", b, k) && !parseFrequencyClipId("f-am-0550", b, k) &&
        !parseFrequencyClipId("f-AM-550", b, k) && !parseFrequencyClipId("f-xx-1000", b, k) &&
        !parseFrequencyClipId("f-am-55x", b, k) && !parseFrequencyClipId("am", b, k) && !parseFrequencyClipId("f-am-", b, k));
  // A WAV made with wavHeader reads back; another chunk ahead of "data" is skipped.
  uint8_t w[64];
  wavHeader(w, 16000, 4);
  w[44] = 1, w[45] = 2, w[46] = 3, w[47] = 4;
  size_t start = 0, len = 0;
  WavFormat f;
  CHECK(wavSamples(w, 48, start, len, f) && start == 44 && len == 4 && f.rate == 16000 && f.bits == 16 && f.channels == 1);
  uint8_t x[64];
  memcpy(x, w, 36);
  const uint8_t list[10] = {'L', 'I', 'S', 'T', 2, 0, 0, 0, 'a', 'b'};  // a 2-byte chunk
  memcpy(x + 36, list, 10);
  memcpy(x + 46, w + 36, 12);
  CHECK(wavSamples(x, 58, start, len, f) && start == 54 && len == 4);
  CHECK(!wavSamples(w, 11, start, len, f));
  w[20] = 3;  // float, not PCM
  CHECK(!wavSamples(w, 48, start, len, f));
}

#include "settings_keep.h"

// What happens to each saved setting and file (settings_registry.h): a slip here loses settings.
static void testSettingsKeep() {
  using settings::Keep;
  using settings::keyKeep;
  using settings::keyMatches;
  using settings::pathKeep;
  CHECK(keyMatches("%sOn", "backOn"));
  CHECK(keyMatches("%sOn", "z2On"));
  CHECK(!keyMatches("%sOn", "On"));         // %s needs at least one character
  CHECK(!keyMatches("%sN", "backNm"));      // the rest must match to the end
  CHECK(keyMatches("%sNm", "backNm"));
  CHECK(keyMatches("khz%d", "khz0"));
  CHECK(keyMatches("khz%d", "khz12"));
  CHECK(!keyMatches("khz%d", "khz"));
  CHECK(!keyMatches("khz%d", "khzA"));
  CHECK(keyMatches("*", "anything"));
  CHECK(keyKeep("shantyman", "vol") == Keep::Backup);
  CHECK(keyKeep("shantyman", "fav2") == Keep::Backup);
  CHECK(keyKeep("shantyman", "flrCol") == Keep::Backup);
  CHECK(keyKeep("shantyman", "z3DPin") == Keep::Backup);
  CHECK(keyKeep("shantyman", "gKey") == Keep::Drop);      // listed exactly: wins over any pattern
  CHECK(keyKeep("shantyman", "notListed") == Keep::Drop);  // unknown: never written by a restore
  CHECK(keyKeep("net", "pass") == Keep::Carry);
  CHECK(keyKeep("halinks", "token") == Keep::Carry);
  CHECK(keyKeep("philco", "vol") == Keep::Drop);
  CHECK(keyKeep("nope", "vol") == Keep::Drop);
  CHECK(pathKeep("/stations.json") == Keep::Backup);
  CHECK(pathKeep("/profiles/abc.json") == Keep::Backup);
  CHECK(pathKeep("/profiles/a/b.json") == Keep::Drop);  // one level only
  CHECK(pathKeep("/profiles/") == Keep::Drop);
  CHECK(pathKeep("/announce/custom/am.mp3") == Keep::Carry);
  CHECK(pathKeep("/announce/el_hostess40s/am.mp3") == Keep::Drop);  // the app's own files
  CHECK(pathKeep("/sessions.json") == Keep::Carry);
  CHECK(pathKeep("/lc/40.7_-74.0.json") == Keep::Drop);
  CHECK(pathKeep("/index.html") == Keep::Drop);
  CHECK(settings::restorablePath("/tls/cert.pem"));
  CHECK(!settings::restorablePath("/sessions.json"));      // Carry: never from a backup
  CHECK(!settings::restorablePath("/profiles/../index.html"));
  CHECK(!settings::restorablePath("//stations.json"));
  CHECK(!settings::restorablePath("stations.json"));
  CHECK(settings::backupSpace("shantyman"));
  CHECK(!settings::backupSpace("rb"));
  CHECK(!settings::backupSpace("philco"));
  // Every entry: a reason for anything not backed up, and nothing listed twice.
  for (size_t i = 0; i < sizeof settings::KEYS / sizeof *settings::KEYS; i++) {
    auto& k = settings::KEYS[i];
    CHECK(k.keep == Keep::Backup || strlen(k.why) > 0);
    for (size_t j = 0; j < i; j++) CHECK(strcmp(k.ns, settings::KEYS[j].ns) || strcmp(k.key, settings::KEYS[j].key));
  }
  for (auto& p : settings::FILES) CHECK(p.path[0] == '/' && (p.keep == Keep::Backup || strlen(p.why) > 0));
}

int main() {
  testSettingsKeep();
  testSpokenNumbers();
  testPacks();
  testNbfm();
  testSame();
  testRdsAndWeatherBand();
  testWxAlerts();
  testHolidays();
  testCast();
  testLibraryUrls();
  testAcme();
  testDevicesAndRollback();
  testVoice();
  testLedLayout();
  testIr();
  testTuner();
  testLocation();
  testChecksum();
  testListLine();
  testTiles();
  testPathSafety();
  testUpnpHostile();
  testLightColor();
  testControlsMore();
  testHubLogic();
  testLinkProto();
  testUpnp();
  testLedPower();
  testMusic();
  testLightFx();
  testFccReal();
  testHaptic();
  testLocalFcc();
  testSubnets();
  testControls();
  testFeatures();
  testCalendar();
  testDaySpec();
  testEibiDates();
  testEibi();
  testParse();
  testWindows();
  testFind();
  testNext();
  testDialMap();
  testTapHold();
  testPower();
  testOutage();
  testUrl();
  testGuestCodes();
  if (failures) {
    std::printf("%d check(s) failed\n", failures);
    return 1;
  }
  std::printf("All core tests passed\n");
  return 0;
}
