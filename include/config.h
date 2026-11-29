#pragma once
// Pin map and tunables. Main board: ESP32-P4 (Waveshare ESP32-P4-WIFI6-DEV-KIT); the ESP32-S3
// pin map below it is kept so the firmware still builds for an S3 (the spare board).
//
// Avoid: GPIO 0/3/45/46 (strapping), 19/20 (native USB, used for flashing/serial),
// 26-37 (flash + octal PSRAM), 38/48 (on-board RGB LED, depends on board revision).
//
// Pushbuttons, encoder pushes and limit switches go through an MCP23017 I/O expander
// on I2C, so the ESP32 pins stay free for encoders, stepper, LEDs, relays and Stage 2.

#include <stdint.h>
#include <sdkconfig.h>

#if defined(CONFIG_IDF_TARGET_ESP32P4)
// ---------- ESP32-P4 board (Waveshare ESP32-P4-WIFI6-DEV-KIT): the one board for everything.
// Wi-Fi comes through the onboard ESP32-C6 (SDIO, GPIO 14-19 + 54: leave alone), and the board's
// own Ethernet, SD card, USB and audio codec use more pins. These are picked from the 40-pin
// header's free GPIOs — VERIFY every one against Waveshare's pin definition before wiring.
constexpr int PIN_I2C_SDA = 7;
constexpr int PIN_I2C_SCL = 8;
constexpr uint8_t MCP23017_ADDR = 0x20;
constexpr uint8_t INA219_ADDR = 0x40;

// EC11 fallback encoders: not wired on the P4 build (the haptic knobs report over I2C); -1 = none.
constexpr int PIN_ENC_VOL_A = -1, PIN_ENC_VOL_B = -1;
constexpr int PIN_ENC_TREB_A = -1, PIN_ENC_TREB_B = -1;
constexpr int PIN_ENC_BASS_A = -1, PIN_ENC_BASS_B = -1;
constexpr int PIN_ENC_TUNE_A = -1, PIN_ENC_TUNE_B = -1;

constexpr uint8_t MCP_KEY_FIRST = 0;
constexpr uint8_t MCP_ENC_VOL_PUSH = 8;
constexpr uint8_t MCP_ENC_TREB_PUSH = 9;
constexpr uint8_t MCP_ENC_BASS_PUSH = 10;
constexpr uint8_t MCP_ENC_TUNE_PUSH = 11;
constexpr uint8_t MCP_DRAWER_SWITCH = 12;
constexpr uint8_t MCP_HOME_SWITCH = 13;
constexpr int PIN_MCP_INT = 46;

constexpr int PIN_STEP = 20;
constexpr int PIN_DIR = 21;
constexpr int PIN_STEPPER_EN = 22;

constexpr int PIN_LED_DATA = 23;

constexpr int PIN_I2S_MCLK = 3;
constexpr int PIN_I2S_BCK = 4;
constexpr int PIN_I2S_LRCK = 5;
constexpr int PIN_I2S_DIN = 6;
constexpr int MUSIC_SAMPLE_RATE = 16000;

constexpr int PIN_IOT_RELAY = 32;
constexpr int PIN_SUB_RELAY = 33;
constexpr bool SUB_RELAY_ACTIVE_HIGH = true;

constexpr int PIN_SI4732_RESET = 47;
constexpr int PIN_INPUT_RELAY = 48;
// The board's BOOT button, read after start-up: held 10 s within 2 minutes of power-on it opens
// admin password recovery (VERIFY: GPIO 35 is the P4's BOOT strap on the Waveshare kit).
#define PIN_RECOVERY_BTN 35
#else  // ESP32-S3-DevKitC-1 N16R8 (the earlier plan; kept building as a spare)
// ---------- I2C bus (MCP23017 0x20, INA219 0x40, AS5600 0x36, Stage 2: Si4732 0x11/0x63)
constexpr int PIN_I2C_SDA = 8;
constexpr int PIN_I2C_SCL = 9;
constexpr uint8_t MCP23017_ADDR = 0x20;
constexpr uint8_t INA219_ADDR = 0x40;

// ---------- Rotary encoders (A/B on ESP32 pins, hardware pulse counters)
constexpr int PIN_ENC_VOL_A = 4,  PIN_ENC_VOL_B = 5;    // upper left
constexpr int PIN_ENC_TREB_A = 6, PIN_ENC_TREB_B = 7;   // lower left
constexpr int PIN_ENC_BASS_A = 15, PIN_ENC_BASS_B = 16; // upper right
constexpr int PIN_ENC_TUNE_A = 17, PIN_ENC_TUNE_B = 18; // lower right

// ---------- MCP23017 pins (0-7 = port A, 8-15 = port B). All inputs, pulled up, active low.
// Pushbuttons ("keys") on MCP pins 0-7, left to right; what each does is set in the app.
// The panel has 6: Power, AM, SW, FM, Phono, Bluetooth by default.
constexpr uint8_t MCP_KEY_FIRST = 0;  // keys 1-8 = pins 0-7
constexpr uint8_t MCP_ENC_VOL_PUSH = 8;
constexpr uint8_t MCP_ENC_TREB_PUSH = 9;
constexpr uint8_t MCP_ENC_BASS_PUSH = 10;
constexpr uint8_t MCP_ENC_TUNE_PUSH = 11;
constexpr uint8_t MCP_DRAWER_SWITCH = 12;  // closed = drawer closed
constexpr uint8_t MCP_HOME_SWITCH = 13;    // closed = pointer at home (left end)
constexpr int PIN_MCP_INT = 10;            // optional; firmware polls if not wired

// ---------- Dial pointer: 28BYJ-48 (bipolar mod) on TMC2209 in STEP/DIR mode
constexpr int PIN_STEP = 39;
constexpr int PIN_DIR = 40;
constexpr int PIN_STEPPER_EN = 41;  // TMC2209 EN is active low

// ---------- Dial lights: SK6812 RGBW via 74AHCT125
constexpr int PIN_LED_DATA = 42;

// ---------- Music input for light effects: PCM1808 ADC over I2S (ESP32 is the clock master).
// PCM1808 straps: FMT = GND (I2S), MD0 = MD1 = GND (slave). Left in = WiiM sub out (split off
// the Fosi feed with an RCA Y); right in = optional full range from a speaker-to-line converter.
constexpr int PIN_I2S_MCLK = 1;   // PCM1808 SCK (256 x fs)
constexpr int PIN_I2S_BCK = 2;
constexpr int PIN_I2S_LRCK = 21;
constexpr int PIN_I2S_DIN = 38;   // PCM1808 OUT
constexpr int MUSIC_SAMPLE_RATE = 16000;

// ---------- Relays
constexpr int PIN_IOT_RELAY = 11;   // Digital Loggers IoT Relay trigger: Fosi + turntable outlets
constexpr int PIN_SUB_RELAY = 12;   // speaker relay between Fosi and sub
constexpr bool SUB_RELAY_ACTIVE_HIGH = true;  // match the module's trigger jumper

// ---------- Reserved for Stage 2 (real radio)
constexpr int PIN_SI4732_RESET = 13;
constexpr int PIN_INPUT_RELAY = 14;  // DPDT: radio vs turntable into WiiM line in
#define PIN_RECOVERY_BTN -1  // no accounts on the S3
#endif

// ---------- Dial geometry
// TMC2209 MS1/MS2 low = 8 microsteps; 28BYJ-48 ≈ 2048 full steps per output turn,
// so ≈ 16,384 steps per output shaft turn.
constexpr long DIAL_TRAVEL_STEPS = 12000;   // full pointer travel; measured during calibration
constexpr float DIAL_MAX_SPEED = 2500.0f;   // steps/s (≈ 9 rpm at the output shaft)
constexpr float DIAL_ACCEL = 4000.0f;       // steps/s^2
constexpr float DIAL_HOME_SPEED = 1200.0f;  // steps/s while seeking the home switch

// LED strip layout behind the dial glass
// Defaults; the counts are set in the app (Setup -> Settings -> LED layout) and saved.
constexpr uint16_t LED_SW_COUNT = 20;   // top scale, first on the strip
constexpr uint16_t LED_AM_COUNT = 20;   // bottom scale, next
constexpr uint16_t LED_MAX = 300;       // all zones together
// The phono drawer light is the rest of the same strip, chained after the dial (data out of
// the last dial LED -> a 3-wire lead with slack at the drawer hinge -> the drawer segment).
constexpr uint16_t LED_DRAWER_COUNT = 8;
// Back-wall glow: leftover strip on the back of the cabinet, facing the wall, chained after the
// drawer, in up to three zones: left side, top, right side (each with its own count and
// direction). 0 until fitted (set the counts in the app: Settings -> LED layout).
constexpr uint16_t LED_BACK_COUNT = 0;  // the top
constexpr uint16_t LED_BACK_SIDE_COUNT = 0;  // each side
// Floor glow: strip under the cabinet's base, facing the floor, last on the chain. Not planned
// yet; 0 until fitted.
constexpr uint16_t LED_FLOOR_COUNT = 0;
constexpr uint16_t LED_COUNT = LED_SW_COUNT + LED_AM_COUNT + LED_DRAWER_COUNT;  // start-up length
// Most the LED strip may draw from the 5 V rail, in mA. Frames that would draw more are
// dimmed evenly. The 5 V rail is a Mean Well RSD-60G-5 (12 A) fed from the 12 V adapter;
// 3500 leaves plenty for the ESP32, stepper and knob controllers and suits the strip's own
// wiring. Raise it only if the strip is fed from both ends with heavier wire.
constexpr uint32_t LED_BUDGET_MA = 3500;

// ---------- Timing
constexpr uint32_t TUNE_SETTLE_MS = 500;      // dial must rest this long before switching stream
constexpr uint32_t FOSI_SETTLE_MS = 2500;     // Fosi power-on to sub relay close
constexpr uint32_t WIIM_POLL_MS = 1000;
constexpr uint32_t PAIRING_TIMEOUT_MS = 120000;
constexpr uint32_t BUTTON_DEBOUNCE_MS = 25;

// Turntable running detection (INA219 on its DC lead). Calibrate on the bench.
constexpr float TURNTABLE_RUNNING_MA = 120.0f;
constexpr uint32_t TURNTABLE_OFF_TIMEOUT_MS = 30UL * 60 * 1000;

// ---------- Network
constexpr const char* MDNS_NAME = "music";  // default name on the network (music.local); changeable in the app
constexpr const char* NTP_SERVER = "pool.ntp.org";
constexpr const char* RADIO_BROWSER_HOST = "de1.api.radio-browser.info";
// Shortwave schedule files (sked-b26.csv etc.), checked daily by sked_update.
constexpr const char* EIBI_BASE_URL = "http://www.eibispace.de/dx/";
// Firmware updates: latest GitHub release of this repo (assets firmware.bin, littlefs.bin).
constexpr const char* FW_RELEASES_API = "https://api.github.com/repos/sagron/philco-radio/releases/latest";
// Local AM/FM stations (US): ZIP -> coordinates, then the FCC's radius queries (text output).
// VERIFY on the bench: the query parameters and that list=4 gives the pipe-delimited text.
constexpr const char* ZIP_GEOCODE_URL = "https://api.zippopotam.us/us/";
constexpr const char* FCC_FM_QUERY = "https://transition.fcc.gov/fcc-bin/fmq?freq=88.1&fre2=107.9&list=4&size=9";
constexpr const char* FCC_AM_QUERY = "https://transition.fcc.gov/fcc-bin/amq?freq=530&fre2=1700&list=4&size=9";
constexpr int LOCAL_FM_KM = 120;   // search radius; the ranking keeps what you'd actually hear
constexpr int LOCAL_AM_KM = 150;
// Station data built weekly by .github/workflows/stations.yml from each regulator's data,
// Wikidata and Radio Browser, as 2° map tiles: only the tiles around the place are downloaded,
// and each must match the size and SHA-256 in its block index. (US: the FCC live search is the
// fallback.) LOCAL_FM_KM is the default range; it's a setting (AM a quarter further).
constexpr const char* STATION_LIST_BASE = "https://raw.githubusercontent.com/sagron/philco-radio/station-data/";
constexpr size_t STATION_LIST_MAX_BYTES = 2u << 20;  // one tile
// Internet check (a tiny "204 No Content" page). WiFi can be up while the internet is down.
constexpr const char* INTERNET_CHECK_URL = "http://connectivitycheck.gstatic.com/generate_204";

#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif
