#include "dial.h"

#include <AccelStepper.h>
#include <ArduinoJson.h>
#include <LittleFS.h>

#include "config.h"
#include "inputs.h"

using philco::Band;
using philco::CalPoint;
using philco::DialMap;

namespace dial {

static AccelStepper stepper(AccelStepper::DRIVER, PIN_STEP, PIN_DIR);
static DialMap calibration = DialMap::defaults(DIAL_TRAVEL_STEPS);
static volatile bool homing = false;
static volatile bool isHomed = false;
static volatile long target = 0;
static volatile bool targetChanged = false;

// The home switch lives on the MCP23017 (I2C), which the main loop also uses. Reading it
// from this task is safe because the Arduino Wire library on ESP32 locks the bus.
static void task(void*) {
  for (;;) {
    if (homing) {
      // Creep left at constant speed until the switch closes; call that position 0.
      stepper.setMaxSpeed(300);
      stepper.setSpeed(-300);
      long start = stepper.currentPosition();
      bool found = false;
      for (;;) {
        if (inputs::homeSwitchClosed()) {
          found = true;
          break;
        }
        if (start - stepper.currentPosition() > DIAL_TRAVEL_STEPS * 12 / 10) break;
        stepper.runSpeed();
        vTaskDelay(1);  // 1 ms tick: up to 1000 steps/s, plenty for homing
      }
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
      // One call per 1 ms tick caps the rate at ~1000 steps/s. The 28BYJ-48's 64:1
      // gearbox hides the timing jitter. Switch to FastAccelStepper if it sounds rough.
      stepper.run();
      vTaskDelay(1);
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
  xTaskCreatePinnedToCore(task, "dial", 4096, nullptr, 2, nullptr, 1);
}

void home() { homing = true; }
bool homed() { return isHomed; }
bool moving() { return homing || stepper.distanceToGo() != 0; }
DialMap& map() { return calibration; }

void moveToKhz(Band band, uint32_t khz) {
  target = calibration.khzToSteps(band, khz);
  targetChanged = true;
}

void park() {
  target = 0;
  targetChanged = true;
}

void loadCalibration() {
  File f = LittleFS.open("/calibration.json", "r");
  if (!f) return;
  JsonDocument doc;
  if (!deserializeJson(doc, f)) {
    for (int b = 0; b < philco::BAND_COUNT; b++) {
      JsonArray arr = doc[philco::BANDS[b].name];
      if (arr.isNull() || arr.size() < 2) continue;
      std::vector<CalPoint> pts;
      for (JsonArray p : arr) pts.push_back({p[0].as<uint32_t>(), p[1].as<long>()});
      calibration.setPoints(static_cast<Band>(b), pts);
    }
  }
  f.close();
}

bool saveCalibration() {
  JsonDocument doc;
  for (int b = 0; b < philco::BAND_COUNT; b++) {
    JsonArray arr = doc[philco::BANDS[b].name].to<JsonArray>();
    for (const auto& p : calibration.points(static_cast<Band>(b))) {
      JsonArray pt = arr.add<JsonArray>();
      pt.add(p.khz);
      pt.add(p.steps);
    }
  }
  File f = LittleFS.open("/calibration.json", "w");
  if (!f) return false;
  serializeJson(doc, f);
  f.close();
  return true;
}

}  // namespace dial
