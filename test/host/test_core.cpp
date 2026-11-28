// Host-side unit tests for lib/core. Build and run: make -C test/host
#include <cstdio>
#include <cstdlib>

#include "dial_map.h"
#include "eibi.h"
#include "power_seq.h"
#include "station_table.h"
#include "tap_hold.h"
#include "url_util.h"

using namespace philco;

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

  EibiCollector col({{"BBC World Service", "E"}, {"RNZ Pacific", ""}, {"Gone", "E"}}, 2300, 26100);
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

static void testDays() {
  // bit 0 = Sunday
  CHECK(parseDays("") == ALL_DAYS);
  CHECK(parseDays("Mo-Fr") == 0x3E);
  CHECK(parseDays("Sa") == 0x40 && parseDays("Su") == 0x01);
  CHECK(parseDays("Sa,Su") == 0x41 && parseDays("Sa/Su") == 0x41 && parseDays("Sa-Su") == 0x41);
  CHECK(parseDays("Fr-Su") == 0x61);
  CHECK(parseDays("Fr-Mo") == 0x63);       // wraps through the weekend
  CHECK(parseDays("Mo,We,Fr") == 0x2A);
  CHECK(parseDays("Mo,We-Fr") == 0x3A);
  CHECK(parseDays("1245") == 0x36);        // Mo Tu Th Fr
  CHECK(parseDays("67") == 0x41);          // Sa Su
  CHECK(parseDays("7") == 0x01);
  CHECK(parseDays("1-5") == 0x3E);
  CHECK(parseDays("mon-fri") == 0x3E && parseDays("Saturday") == 0x40);
  CHECK(parseDays("irr") == ALL_DAYS && parseDays("Ram") == ALL_DAYS && parseDays("alt") == ALL_DAYS);
  CHECK(parseDays("Mox") == ALL_DAYS);
  CHECK(formatDays(ALL_DAYS) == "" && formatDays(0x3E) == "Mo-Fr" && formatDays(0x41) == "Sa,Su");
  CHECK(formatDays(0x61) == "Fr-Su" && formatDays(0x3A) == "Mo,We-Fr" && formatDays(0x2A) == "Mo,We,Fr");
  for (int m = 1; m < 128; m++) CHECK(parseDays(formatDays((uint8_t)m)) == m);  // round trip

  // Days are the UTC day the slot starts on.
  TimeWindow sat{1380, 60, parseDays("Sa")};   // Sa 23:00-01:00
  CHECK(sat.contains(1400, 6));    // Sat 23:20
  CHECK(sat.contains(30, 0));      // Sun 00:30: continuation of Saturday's slot
  CHECK(!sat.contains(30, 6));     // Sat 00:30: that would be Friday's slot
  CHECK(!sat.contains(1400, 0));   // Sun 23:20
  CHECK(sat.contains(30, -1));     // weekday unknown: ignore days
  TimeWindow wk{1080, 1140, parseDays("Mo-Fr")};
  CHECK(wk.contains(1100, 5) && !wk.contains(1100, 6) && !wk.contains(1100, 0));
  TimeWindow allSun{0, 0, parseDays("Su")};    // 0000-2400 Sundays
  CHECK(allSun.contains(700, 0) && !allSun.contains(700, 1));
  TimeWindow sunMid{1380, 60, parseDays("Su")};  // Sun 23:00 -> Mon 01:00 (wraps Sat->Sun at index 0)
  CHECK(sunMid.contains(30, 1) && !sunMid.contains(30, 0));

  StationTable t;
  Station a; a.band = Band::SW; a.khz = 9410; a.name = "Weekday"; a.windows.push_back({1080, 1140, 0x3E});
  Station b; b.band = Band::SW; b.khz = 9410; b.name = "Weekend"; b.windows.push_back({1080, 1140, 0x41});
  t.stations = {a, b};
  CHECK(t.find(Band::SW, 9410, 1100, 3)->name == "Weekday");
  CHECK(t.find(Band::SW, 9410, 1100, 0)->name == "Weekend");
  CHECK(t.next(Band::SW, 9000, 1100, +1, 6)->name == "Weekend");

  // Collector keeps same-time slots that differ only by days
  EibiCollector col({{"X", ""}}, 2300, 26100);
  col.feed("9410;1800-1900;Mo-Fr;G;X;E;Af");
  col.feed("9410;1800-1900;Sa,Su;G;X;E;Af");
  CHECK(col.rows(0).size() == 2);
}

int main() {
  testDays();
  testEibi();
  testParse();
  testWindows();
  testFind();
  testNext();
  testDialMap();
  testTapHold();
  testPower();
  testUrl();
  if (failures) {
    std::printf("%d check(s) failed\n", failures);
    return 1;
  }
  std::printf("All core tests passed\n");
  return 0;
}
