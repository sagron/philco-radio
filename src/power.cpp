#include "power.h"

#include <Adafruit_INA219.h>

#include "app_state.h"
#include "config.h"
#include "net_task.h"
#include "power_seq.h"

namespace power {

static shantyman::PowerSequencer seq(FOSI_SETTLE_MS, TURNTABLE_OFF_TIMEOUT_MS);
static Adafruit_INA219 ina(INA219_ADDR);
static bool inaOk = false;
static bool spinning = false;
static uint32_t lastIna = 0;
static shantyman::PowerOutputs applied;
static bool firstApply = true;

static void writeSubRelay(bool closed) {
  digitalWrite(PIN_SUB_RELAY, (closed == SUB_RELAY_ACTIVE_HIGH) ? HIGH : LOW);
}

void begin() {
  // Relays default open/off so a controller restart can never pop the sub.
  pinMode(PIN_IOT_RELAY, OUTPUT);
  digitalWrite(PIN_IOT_RELAY, LOW);
  pinMode(PIN_SUB_RELAY, OUTPUT);
  writeSubRelay(false);
  inaOk = ina.begin(&Wire);
  if (!inaOk) log_w("INA219 not found; turntable treated as stopped");
}

void on() { seq.requestOn(millis()); }
void off() { seq.requestOff(millis()); }
bool turntableRunning() { return spinning; }
bool audioReady() { return applied.audioOn; }
bool inaPresent() { return inaOk; }
static float lastMa = 0;
float currentMa() { return lastMa; }

static volatile bool outageNow = false;
void setOutage(bool on) {
  outageNow = on;
  if (!on) firstApply = true;
}

static bool testing = false;
static bool testOutlet = false, testSub = false;
void testRelays(bool outlet, bool sub) {
  testing = true;
  testOutlet = outlet;
  testSub = sub;
}
void releaseTest() {
  testing = false;
  firstApply = true;  // re-apply the sequencer's outputs
}

void update(uint32_t now) {
  if (inaOk && now - lastIna > 250) {
    lastIna = now;
    lastMa = ina.getCurrent_mA();
    spinning = lastMa > TURNTABLE_RUNNING_MA;
  }
  if (outageNow) {
    writeSubRelay(false);
    digitalWrite(PIN_IOT_RELAY, LOW);
    return;
  }
  if (testing) {
    writeSubRelay(testSub);
    digitalWrite(PIN_IOT_RELAY, testOutlet ? HIGH : LOW);
    return;
  }
  shantyman::PowerOutputs o = seq.update(now, spinning, state.subOn && state.hasSub);

  // Order matters: on the way down, mute and open the sub relay before the outlet drops;
  // on the way up the sequencer has already waited for the Fosi to settle.
  if (firstApply || o.audioOn != applied.audioOn) {
    net::post(net::JobType::Mute, "", (o.audioOn && !state.muted) ? 0 : 1);
  }
  if (firstApply || o.subRelay != applied.subRelay) writeSubRelay(o.subRelay);
  if (firstApply || o.outlet != applied.outlet) digitalWrite(PIN_IOT_RELAY, o.outlet ? HIGH : LOW);
  applied = o;
  firstApply = false;
}

}  // namespace power
