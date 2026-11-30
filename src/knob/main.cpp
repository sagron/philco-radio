// Haptic knob controller: one ESP32-C3 SuperMini behind each front-panel knob.
//
//   GM4108H-120T gimbal BLDC motor (hollow shaft) ── SimpleFOC Mini driver ── this board ── I2C ── main ESP32
//   MT6701 angle sensor (SSI) ──────────────────────────────────┘
//
// It runs the motor from the shared haptic logic (lib/core/haptic.*): clicks, end stops,
// the off notch, and turning the knob to a position the main ESP32 asks for. The main
// ESP32 reads the knob's position and push switch over I2C (lib/core/knob_proto.*).
//
// Address: KNOB_ADDR_BASE + 0..3 from two strap pins (leave open = 0; bridge to GND to set):
//   upper-left 0, lower-left 1, upper-right 2, lower-right 3.
//
// VERIFY on the bench: motor pole pairs, sensor direction, and that GPIO8 (the board's LED)
// is happy as I2C SDA with the bus pull-ups.
#include <Arduino.h>
#include <Preferences.h>
#include <SPI.h>
#include <SimpleFOC.h>
#include <Wire.h>

#include "haptic.h"
#include "knob_proto.h"

using namespace shantyman;

// ---- pins (ESP32-C3 SuperMini)
constexpr int PIN_PWM_A = 0, PIN_PWM_B = 1, PIN_PWM_C = 3, PIN_EN = 10;
constexpr int PIN_SSI_CLK = 6, PIN_SSI_DO = 5, PIN_SSI_CS = 7;
constexpr int PIN_SDA = 8, PIN_SCL = 9;
constexpr int PIN_PUSH = 4;
constexpr int PIN_ADDR0 = 20, PIN_ADDR1 = 21;

// ---- MT6701 over SSI: 24 clocks per read, the first 14 bits are the angle (MSB first).
// VERIFY on the bench: SPI mode 2 at 1 MHz, and the bit alignment.
class MT6701Sensor : public Sensor {
 public:
  explicit MT6701Sensor(int cs) : cs_(cs) {}
  void begin(SPIClass* spi) {
    spi_ = spi;
    pinMode(cs_, OUTPUT);
    digitalWrite(cs_, HIGH);
    Sensor::init();
  }
  float getSensorAngle() override {
    spi_->beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE2));
    digitalWrite(cs_, LOW);
    uint32_t v = (uint32_t)spi_->transfer(0) << 16;
    v |= (uint32_t)spi_->transfer(0) << 8;
    v |= spi_->transfer(0);
    digitalWrite(cs_, HIGH);
    spi_->endTransaction();
    uint32_t raw = (v >> 10) & 0x3FFF;  // 14-bit angle
    return raw * (_2PI / 16384.0f);
  }

 private:
  int cs_;
  SPIClass* spi_ = nullptr;
};

// ---- motor
constexpr int POLE_PAIRS = 11;         // iFlight GM4108H-120T: 24N22P, 11.1 ohm
constexpr float SUPPLY_V = 12.0f;
constexpr float TORQUE_V = 6.0f;       // volts at full haptic torque: ~0.54 A in a 4108 (raise for firmer stops)

static BLDCMotor motor(POLE_PAIRS);
static BLDCDriver3PWM driver(PIN_PWM_A, PIN_PWM_B, PIN_PWM_C, PIN_EN);
static MT6701Sensor sensor(PIN_SSI_CS);
static Haptic haptic;
static Preferences prefs;

// Shared with the I2C callbacks (they run on another task).
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool pendingConfig = false, pendingMove = false, pendingZero = false, pendingMotor = false;
static HapticConfig newConfig;
static int16_t newTarget = 0;
static bool newMotorOn = true;
static uint8_t statusBuf[KNOB_STATUS_LEN];
static bool motorOn = true;
static bool sensorOk = false;

static void onReceive(int n) {
  uint8_t buf[16];
  int len = 0;
  while (Wire.available() && len < (int)sizeof buf) buf[len++] = Wire.read();
  while (Wire.available()) Wire.read();
  if (len < 1) return;
  portENTER_CRITICAL(&mux);
  switch (buf[0]) {
    case KNOB_CONFIG:
      if (decodeConfig(buf, len, newConfig)) pendingConfig = true;
      break;
    case KNOB_MOVE:
      if (len >= 3) {
        newTarget = (int16_t)(buf[1] | (buf[2] << 8));
        pendingMove = true;
      }
      break;
    case KNOB_ZERO: pendingZero = true; break;
    case KNOB_MOTOR:
      if (len >= 2) {
        newMotorOn = buf[1] != 0;
        pendingMotor = true;
      }
      break;
  }
  portEXIT_CRITICAL(&mux);
}

static void onRequest() {
  uint8_t copy[KNOB_STATUS_LEN];
  portENTER_CRITICAL(&mux);
  memcpy(copy, statusBuf, sizeof copy);
  portEXIT_CRITICAL(&mux);
  Wire.write(copy, sizeof copy);
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_PUSH, INPUT_PULLUP);
  pinMode(PIN_ADDR0, INPUT_PULLUP);
  pinMode(PIN_ADDR1, INPUT_PULLUP);
  delay(5);
  uint8_t addr = KNOB_ADDR_BASE + (digitalRead(PIN_ADDR0) ? 0 : 1) + (digitalRead(PIN_ADDR1) ? 0 : 2);

  SPI.begin(PIN_SSI_CLK, PIN_SSI_DO, -1, PIN_SSI_CS);
  sensor.begin(&SPI);
  motor.linkSensor(&sensor);

  driver.voltage_power_supply = SUPPLY_V;
  driver.voltage_limit = TORQUE_V * 1.5f;
  driver.init();
  motor.linkDriver(&driver);
  motor.controller = MotionControlType::torque;
  motor.torque_controller = TorqueControlType::voltage;
  motor.voltage_limit = TORQUE_V;
  motor.init();
  sensorOk = motor.initFOC() == 1;  // finds the sensor-to-magnet alignment (knob twitches briefly)
  if (!sensorOk) Serial.println("FOC init failed: check the magnet, sensor and motor wiring");

  prefs.begin("knob", false);
  haptic.setZeroValue(prefs.getFloat("zero", motor.shaftAngle()));
  HapticConfig start;  // until the main ESP32 sends this knob's job: free, light clicks
  start.bounded = false;
  start.width = 15 * PI / 180;
  start.detent = 0.15f;
  haptic.configure(start, motor.shaftAngle());

  Wire.onReceive(onReceive);
  Wire.onRequest(onRequest);
  Wire.begin(addr, PIN_SDA, PIN_SCL, 400000);
  Serial.printf("Haptic knob at I2C 0x%02X\n", addr);
}

void loop() {
  motor.loopFOC();
  float angle = motor.shaftAngle(), vel = motor.shaftVelocity();

  if (pendingConfig || pendingMove || pendingZero || pendingMotor) {
    portENTER_CRITICAL(&mux);
    bool cfg = pendingConfig, mv = pendingMove, zero = pendingZero, mot = pendingMotor;
    HapticConfig c = newConfig;
    int16_t target = newTarget;
    bool on = newMotorOn;
    pendingConfig = pendingMove = pendingZero = pendingMotor = false;
    portEXIT_CRITICAL(&mux);
    if (cfg) haptic.configure(c, angle);
    if (zero) {
      haptic.setZero(angle);
      prefs.putFloat("zero", angle);
    }
    if (mv) haptic.moveTo(target);
    if (mot) {
      motorOn = on;
      on ? motor.enable() : motor.disable();
    }
  }

  float torque = haptic.update(angle, vel);
  motor.move(motorOn && sensorOk ? torque * TORQUE_V : 0);

  // Push switch: debounced, counted on press so a quick tap between reads still shows up.
  static bool pressed = false;
  static uint8_t pushes = 0;
  static uint32_t changedAt = 0;
  bool raw = digitalRead(PIN_PUSH) == LOW;
  if (raw != pressed && millis() - changedAt > 25) {
    pressed = raw;
    changedAt = millis();
    if (pressed) pushes++;
  }

  KnobStatus s;
  s.position = haptic.position();
  s.pushes = pushes;
  s.pressed = pressed;
  s.moving = haptic.moving();
  s.motorOn = motorOn;
  s.sensorOk = sensorOk;
  uint8_t buf[KNOB_STATUS_LEN];
  encodeStatus(s, buf);
  portENTER_CRITICAL(&mux);
  memcpy(statusBuf, buf, sizeof buf);
  portEXIT_CRITICAL(&mux);
}
