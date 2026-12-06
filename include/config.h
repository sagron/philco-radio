#pragma once
// Pin map and tunables for the ESP32-P4 board (Waveshare ESP32-P4-WIFI6-DEV-KIT).
//
// Pushbuttons, encoder pushes and limit switches go through an MCP23017 I/O expander
// on I2C, so the ESP32 pins stay free for encoders, stepper, LEDs, relays and Stage 2.

#include <stdint.h>
#include <sdkconfig.h>

#if !defined(CONFIG_IDF_TARGET_ESP32P4)
#error "This firmware is for the ESP32-P4 (env shantyman); the ESP32-S3 build was removed."
#endif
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
// Stage 2 receiver (src/tuner.cpp): its line-level volume (0-63; 58 leaves headroom so loud
// stations don't clip the WiiM's input) and FM de-emphasis (75 µs in the Americas, 50 elsewhere).
constexpr uint8_t TUNER_VOLUME = 58;
// The weather receiver (an Si4743, src/wxwatch.cpp; the main receiver is the Si4732): parked on
// the weather band all the time, its audio into an ADC pin through a coupling capacitor and a
// mid-supply bias, where the SAME alert data and the 1050 Hz tone are decoded. PIN_WX_ROUTE drives
// an analog switch (or relay) ahead of the input relay: high puts the weather receiver's audio on
// the WiiM's line input instead of the main receiver's, for the live broadcast. Its SEN pin low
// (I2C 0x11), the main receiver's high (0x63); its reset held low by a pull-down until the main
// receiver has been found. -1 = not fitted. VERIFY: GPIO 49 is ADC2 channel 0 on the P4 (ADC1's pins 16-23 are all taken), and that
// continuous sampling works on ADC2; if not, the PCM1808's spare input is the fallback.
constexpr int PIN_WX_RESET = 27;
constexpr int PIN_WX_AUDIO = 49;
constexpr int PIN_WX_ROUTE = 26;
// The USB SDR weather receiver (env shantyman-sdr): the dongle on the P4's high-speed USB host
// port, its audio out of a PCM5102A I2S DAC (its line out to the audio switch's weather input).
// VERIFY these three on the header; -1 = no DAC (alerts still decode; the live broadcast falls
// back to the stream address).
constexpr int PIN_WX_DAC_BCK = 24;
constexpr int PIN_WX_DAC_WS = 25;
constexpr int PIN_WX_DAC_DOUT = 28;
constexpr uint8_t WX_RX_ADDR = 0x11;
constexpr int WX_AUDIO_RATE = 16000;
constexpr int TUNER_FM_DEEMPHASIS_US = 75;
// The board's BOOT button, read after start-up: held 10 s within 2 minutes of power-on it opens
// admin password recovery (VERIFY: GPIO 35 is the P4's BOOT strap on the Waveshare kit).
#define PIN_RECOVERY_BTN 35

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
constexpr const char* MDNS_NAME = "shantyman";  // name on the network until the radio is named (then shantyman-<name>.local); changeable in the app
constexpr const char* NTP_SERVER = "pool.ntp.org";
constexpr const char* RADIO_BROWSER_HOST = "de1.api.radio-browser.info";
// Shortwave schedule files (sked-b26.csv etc.), checked daily by sked_update.
constexpr const char* EIBI_BASE_URL = "http://www.eibispace.de/dx/";
// Firmware updates: latest GitHub release of this repo (assets firmware.bin, littlefs.bin).
constexpr const char* FW_RELEASES_API = "https://api.github.com/repos/sagron/shantyman-radio/releases/latest";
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
constexpr const char* STATION_LIST_BASE = "https://raw.githubusercontent.com/sagron/shantyman-radio/station-data/";
constexpr size_t STATION_LIST_MAX_BYTES = 2u << 20;  // one tile
// Internet check (a tiny "204 No Content" page). WiFi can be up while the internet is down.
constexpr const char* INTERNET_CHECK_URL = "http://connectivitycheck.gstatic.com/generate_204";

#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif

// The Shantyman voice service: api.shantyman.app (a Cloudflare Worker in front of the AWS Lambda; cloud/cf-setup.sh). Radios set themselves up
// here, and Alexa and Google reach them through it. A radio can be pointed elsewhere under
// Settings → Alexa & Google → Advanced (for example a copy you run yourself).
#ifndef VOICE_SERVICE_URL
#define VOICE_SERVICE_URL "https://api.shantyman.app"
#endif
