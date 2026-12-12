#include "dial.h"

#include <AccelStepper.h>
#include <ArduinoJson.h>
#include <LittleFS.h>

#include "config.h"
#include "inputs.h"
#include "settings.h"
#include "mem.h"

using shantyman::Band;
using shantyman::CalPoint;
using shantyman::DialMap;

namespace dial {

static AccelStepper stepper(AccelStepper::DRIVER, PIN_STEP, PIN_DIR);
static DialMap calibration = DialMap::defaults(DIAL_TRAVEL_STEPS);
static volatile bool homing = false;
static volatile bool isHomed = false;
static volatile long target = 0;
static volatile bool targetChanged = false;
static volatile bool held = false;  // a power cut (suspend)
static bool pinsLow = false;

// The home switch lives on the MCP23017 (I2C), which the main loop also uses. Reading it
// from this task is safe because the Arduino Wire library on ESP32 locks the bus.
static void task(void*) {
  for (;;) {
    if (held) {
      if (!pinsLow) {  // here, in the task that steps: no pulse is ever cut in half
        digitalWrite(PIN_STEP, LOW);
        digitalWrite(PIN_DIR, LOW);
        digitalWrite(PIN_STEPPER_EN, LOW);
        pinsLow = true;
      }
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (pinsLow) {
      pinsLow = false;
      stepper.enableOutputs();
      homing = true;  // the pointer may have slipped as the supply went
    }
    if (homing && !inputs::ok()) {
      // No front panel fitted yet (Stage 1): there's no home switch to seek, so don't
      // spend 10+ seconds stepping a motor that isn't there.
      homing = false;
      isHomed = false;
      stepper.setCurrentPosition(0);
    }
    if (homing) {
      // Creep left at constant speed until the switch closes; call that position 0.
      stepper.setMaxSpeed(DIAL_HOME_SPEED);
      stepper.setSpeed(-DIAL_HOME_SPEED);
      long start = stepper.currentPosition();
      bool found = false;
      for (;;) {
        if (inputs::homeSwitchClosed()) {
          found = true;
          break;
        }
        if (start - stepper.currentPosition() > DIAL_TRAVEL_STEPS * 12 / 10) break;
        if (held) break;  // the power went while homing: it homes again when it's back
        stepper.runSpeed();
        taskYIELD();  // the I2C switch read (~0.1 ms) already paces this loop
      }
      if (held) continue;  // homing stays asked for
      stepper.setCurrentPosition(0);
      stepper.setMaxSpeed(DIAL_MAX_SPEED);
      isHomed = found;
      if (!found) log_e("Dial homing failed: home switch never closed");
      homing = false;
      targetChanged = true;
    }
    if (targetChanged) {
      targetChanged = false;
      stepper.moveTo(target);
    }
    if (stepper.distanceToGo() != 0) {
      // Spin on run() while moving. This task shares core 1 at the same priority as the
      // main loop, which sleeps between iterations, so the loop still runs on schedule.
      stepper.run();
      taskYIELD();
    } else {
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }
}

void begin() {
  stepper.setEnablePin(PIN_STEPPER_EN);
  stepper.setPinsInverted(false, false, true);  // TMC2209 EN is active low
  stepper.setMaxSpeed(DIAL_MAX_SPEED);
  stepper.setAcceleration(DIAL_ACCEL);
  stepper.enableOutputs();
  loadCalibration();
  mem::mustStart(xTaskCreatePinnedToCore(task, "dial", 4096, nullptr, 1, nullptr, 1) == pdPASS, "dial (task)");
}

void home() { homing = true; }
void suspend(bool on) { held = on; }
bool homed() { return isHomed; }
bool moving() { return homing || stepper.distanceToGo() != 0; }
DialMap& map() { return calibration; }

void moveToKhz(Band band, uint32_t khz) {
  target = calibration.khzToSteps(band, khz);
  targetChanged = true;
}

void moveToStep(long steps) {
  target = constrain(steps, 0L, DIAL_TRAVEL_STEPS);
  targetChanged = true;
}

void jog(long steps) {
  target = target + steps;
  targetChanged = true;
}

long position() { return stepper.currentPosition(); }

void addCalPoint(Band band, uint32_t khz) {
  std::vector<CalPoint> pts = calibration.points(band);
  long pos = stepper.currentPosition();
  bool replaced = false;
  for (auto& p : pts)
    if (p.khz == khz) {
      p.steps = pos;
      replaced = true;
    }
  if (!replaced) pts.push_back({khz, pos});
  calibration.setPoints(band, pts);
}

void clearCal(Band band) {
  DialMap d = DialMap::defaults(DIAL_TRAVEL_STEPS);
  calibration.setPoints(band, d.points(band));
}

void park() {
  target = 0;
  targetChanged = true;
}

void loadCalibration() {
  JsonDocument doc;
  if (!settings::loadJson("/calibration.json", doc)) {
    for (int b = 0; b < shantyman::BAND_COUNT; b++) {
      JsonArray arr = doc[shantyman::BANDS[b].name];
      if (arr.isNull() || arr.size() < 2 || arr.size() > 32) continue;
      std::vector<CalPoint> pts;
      for (JsonArray p : arr) pts.push_back({p[0].as<uint32_t>(), p[1].as<long>()});
      if (!DialMap::validPoints(pts, DIAL_TRAVEL_STEPS)) {
        log_w("dial: the saved %s calibration doesn't make sense; using the defaults", shantyman::BANDS[b].name);
        continue;
      }
      calibration.setPoints(static_cast<Band>(b), pts);
    }
  }
}

bool saveCalibration() {
  JsonDocument doc;
  for (int b = 0; b < shantyman::BAND_COUNT; b++) {
    JsonArray arr = doc[shantyman::BANDS[b].name].to<JsonArray>();
    for (const auto& p : calibration.points(static_cast<Band>(b))) {
      JsonArray pt = arr.add<JsonArray>();
      pt.add(p.khz);
      pt.add(p.steps);
    }
  }
  return settings::saveJson("/calibration.json", doc);
}

}  // namespace dial
