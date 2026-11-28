// Host-side unit tests for lib/core. Build and run: make -C test/host
#include <cstdio>
#include <cstdlib>

#include "dial_map.h"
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

int main() {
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
