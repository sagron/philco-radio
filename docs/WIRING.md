# Wiring Guide — Stage 1 bench build

Pin numbers match `include/config.h`. If you change a pin there, change it here too.

## Block diagram

```
                     5V 4A adapter (always-on outlet)
                              │
          ┌───────────────────┼───────────────────────────────┬──────────────┐
          │5V                 │5V                             │5V            │5V
   ┌──────┴──────┐     ┌──────┴──────┐                 ┌──────┴─────┐  ┌─────┴─────┐
   │ ESP32-S3    │3V3─►│ MCP23017    │◄── 5 buttons,   │ TMC2209 VM │  │ LED strip │
   │ DevKitC-1   │     │ (0x20)      │    4 enc pushes,│  ──► 28BYJ │  │ SK6812    │
   │ N16R8       │3V3─►│ INA219 (0x40)    drawer, home │      -48   │  │ RGBW      │
   │             │     └──── I2C ─────┘                └────────────┘  └─────▲─────┘
   │  GPIO 4-7,15-18 ◄── 4 encoders A/B                                      │
   │  GPIO 39/40/41  ──► TMC2209 STEP/DIR/EN                                 │
   │  GPIO 42 ──► 74AHCT125 ──► 330Ω ────────────────────────────────────────┘
   │  GPIO 11 ──► Digital Loggers IoT Relay trigger (Fosi + turntable outlets)
   │  GPIO 12 ──► Sub speaker relay module (Fosi output → sub)
   │  USB-C (native USB) ── computer, for flashing and serial logs
   └─────────────┘
```

Grounds: every module's GND goes to one point on the electronics board (star ground).

## Power

| Rail | Source | Feeds |
|---|---|---|
| 5V | 5V 4A adapter via barrel-jack terminal | ESP32 `5V` pin, TMC2209 `VM`, LED strip, 74AHCT125 `VCC`, relay module `VCC` |
| 3.3V | ESP32 `3V3` pin (on-board regulator) | MCP23017 `VCC`, INA219 `VCC`, TMC2209 `VIO`, encoder pull-ups |

Run the MCP23017 and INA219 from **3.3V**, not 5V, so the I2C bus stays at 3.3V.

**Budget (worst case, 5V rail):**

| Load | Current |
|---|---|
| ESP32-S3 with WiFi transmitting | ~0.35 A peaks |
| LED strip, 40 SK6812 at full white channel | ~0.8 A (firmware default brightness ≈ 70%: ~0.6 A) |
| LED strip, amber "no internet" pulse (RGB) | up to ~1.6 A at full brightness, briefly |
| 28BYJ-48 via TMC2209 | ~0.2 A while moving |
| Relay modules (sub now; input relay in Stage 2) | ~0.07 A each |
| MCP23017, INA219, 74AHCT125 | < 0.01 A |
| **Total** | **≈ 2.3 A peak**, well inside the 4 A adapter |

Do **not** power the LED strip through the ESP32's USB port or its 5V pin trace. Run the strip's
5V and GND straight from the barrel terminal, with the 1000 µF capacitor across them at the
strip's input.

## ESP32-S3 pin table

| GPIO | Connects to | Notes |
|---|---|---|
| 8 | I2C SDA → MCP23017 SDA, INA219 SDA | Add 4.7 kΩ pull-up to 3.3V if your boards don't have one |
| 9 | I2C SCL → MCP23017 SCL, INA219 SCL | Same |
| 4 / 5 | Volume encoder A / B | Upper-left knob |
| 6 / 7 | Treble encoder A / B | Lower-left knob |
| 15 / 16 | Bass encoder A / B | Upper-right knob |
| 17 / 18 | Tuning encoder A / B | Lower-right knob |
| 39 | TMC2209 STEP | |
| 40 | TMC2209 DIR | Swap if the pointer moves the wrong way (or flip the motor's A/B coil wires) |
| 41 | TMC2209 EN | Active low; firmware handles it |
| 42 | 74AHCT125 input 1A | LED data |
| 11 | IoT Relay trigger `+` | Trigger `−` to GND |
| 12 | Sub relay module `IN` | |
| 10 | MCP23017 `INTA` (optional) | Firmware polls; leave unconnected for now |
| 13 / 14 | Stage 2: Si4732 RESET / input relay | Leave free |

Pins to keep free: 0, 3, 45, 46 (boot straps), 19/20 (USB), 26–37 (flash + PSRAM), 38/48 (on-board LED).

## Front panel

### Rotary encoders (EC11 with push), ×4

| Encoder pin | Goes to |
|---|---|
| A | ESP32 GPIO (table above) |
| B | ESP32 GPIO |
| C (middle of the 3-pin side) | GND |
| Switch pin 1 | MCP23017 pin (below) |
| Switch pin 2 | GND |

The ESP32's internal pull-ups are weak. For leads longer than ~20 cm, add **10 kΩ from A and B to
3.3V**, and optionally **10 nF from A and B to GND** to calm bounce.

### MCP23017

| MCP pin | Board label | Connects to (other side to GND) |
|---|---|---|
| 0 | GPA0 | Button 1 Power |
| 1 | GPA1 | Button 2 AM |
| 2 | GPA2 | Button 3 SW |
| 3 | GPA3 | Button 4 FM |
| 4 | GPA4 | Button 5 Phono |
| 8 | GPB0 | Volume encoder push |
| 9 | GPB1 | Treble encoder push |
| 10 | GPB2 | Bass encoder push |
| 11 | GPB3 | Tuning encoder push |
| 12 | GPB4 | Drawer microswitch (closed = drawer shut) |
| 13 | GPB5 | Dial home microswitch (closed = pointer at left end) |

Set the address switches/jumpers to **0x20** (A0 = A1 = A2 = 0). Internal pull-ups are enabled
in firmware; every switch simply connects its pin to GND when pressed.

**Kailh Box switches** have two pins: one to the MCP pin, one to GND. Use the JST-XH pigtails:
one 6-pin plug carrying 5 buttons + a shared GND.

**Microswitches (KW12-3):** use `COM` → GND and `NO` → MCP pin. Mount the drawer switch so the
closed drawer presses the lever.

## Dial pointer

### TMC2209 (standalone STEP/DIR mode)

| TMC2209 pin | Connects to |
|---|---|
| VM | 5V rail |
| GND (next to VM) | GND, with a 100 µF capacitor across VM–GND at the module |
| VIO | 3.3V |
| GND (logic side) | GND |
| STEP / DIR / EN | GPIO 39 / 40 / 41 |
| MS1, MS2 | Both to GND → 8 microsteps |
| PDN/UART | Leave unconnected |
| A1, A2 / B1, B2 | Motor coil 1 / coil 2 (see below) |

**Current limit:** set Vref to about **0.3 V** (≈ 0.2 A) with the potentiometer, measured
between the pot and GND, before connecting the motor.

### 28BYJ-48 bipolar mod

The motor ships unipolar (5 wires, red = centre tap). Open the blue cover and cut the PCB trace
that joins the red wire to the two coils (or desolder red). Then:

- Coil 1 = **orange + pink** → TMC2209 A1, A2
- Coil 2 = **yellow + blue** → TMC2209 B1, B2

Check with a multimeter: each coil should read about the same resistance end to end, and there
should be no continuity between the coils.

**Step count:** 8 microsteps × ~2048 full steps per output turn ≈ **16,384 steps per output
shaft turn**. `DIAL_TRAVEL_STEPS` is set during calibration.

## Dial lights

```
ESP32 GPIO 42 ──► 74AHCT125 pin 2 (1A)
                  74AHCT125 pin 1 (1OE) ── GND
                  74AHCT125 pin 3 (1Y) ── 330 Ω ──► strip DIN
                  74AHCT125 pin 14 (VCC) ── 5V, pin 7 (GND) ── GND
                  Unused OE pins (4, 10, 13) ── 5V; unused inputs (5, 9, 12) ── GND
Strip 5V ◄── 5V rail (thick wire straight from the barrel terminal)
Strip GND ◄── GND
1000 µF electrolytic across strip 5V/GND at the strip's input (stripe = GND)
```

Keep the data wire from the 74AHCT125 to the strip short (under ~30 cm). The default layout is
40 LEDs: the first 20 behind the top (shortwave) scale, the next 20 behind the bottom (AM) scale.
Change `LED_COUNT` and the zone constants in `config.h` to match how you cut the strip.

## Power control and audio

### Digital Loggers IoT Power Relay

| Relay terminal | Connects to |
|---|---|
| Trigger `+` | ESP32 GPIO 11 |
| Trigger `−` | GND |

Outlets: **always on** → WiiM Amp Pro, 5V adapter. **Normally off** (switched) → Fosi TP-02
adapter, turntable adapter. Set the Fosi's front switch to **on** permanently.

### Sub speaker relay

| Relay module | Connects to |
|---|---|
| VCC / GND | 5V / GND |
| IN | ESP32 GPIO 12 |
| Trigger jumper | **High** (matches `SUB_RELAY_ACTIVE_HIGH = true`) |
| COM | Fosi speaker output `+` |
| NO | Sub box `+` |
| Fosi `−` | Sub box `−` directly |

Check it clicks reliably from the ESP32's 3.3V. If it doesn't, try the Low setting and set
`SUB_RELAY_ACTIVE_HIGH = false`.

### INA219 (turntable running sensor)

Wire it in series with the turntable adapter's **positive** DC lead:

```
Turntable adapter + ──► INA219 VIN+ ──(shunt)── VIN− ──► turntable DC jack +
Turntable adapter − ─────────────────────────────────► turntable DC jack −  (and to INA219 GND)
```

The INA219's GND must share ground with the turntable supply. Cut and splice the adapter lead,
or make a short barrel-plug adapter cable so the original lead stays intact.

### Audio (no ESP32 involvement)

- Turntable RCA out (preamp switch on **LINE**) → WiiM **Line In**.
- WiiM **Sub Out** → Fosi **RCA in**.
- WiiM speaker terminals → 2 × Dayton PA130-8 (16 AWG).
- Fosi speaker out → sub relay → sub box.
- USB extension from the drawer socket → WiiM USB-A.

## Noise and layout tips

- Keep the stepper motor leads and LED strip leads away from the RCA cables. Cross them at
  right angles if they must meet.
- One star ground on the electronics board. Don't loop ground wires around the cabinet.
- The class-D amps and their adapters are the main noise sources; they matter more in Stage 2
  (AM reception) than now.

## Stage 2 provisions

Leave a 5-pin JST-XH header near the electronics board, wired now:
`3V3, GND, SDA (GPIO 8), SCL (GPIO 9), RST (GPIO 13)`. Also run a spare shielded RCA cable from
the board area to the WiiM, and leave GPIO 14 free for the radio/turntable input relay.

## Bench bring-up order

1. ESP32 alone over USB: flash, check the serial log, open the web app.
2. MCP23017 + one button + one encoder: confirm each press and detent registers once.
3. LED strip through the 74AHCT125: check every lighting state from the app.
4. TMC2209 + motor + home switch: homing, then moves from the app's tuning slider.
5. WiiM over WiFi: volume, mute, play a stream from the station editor.
6. Relays: sub relay with the Fosi (listen for pops), then the IoT relay.
7. INA219 on the turntable lead: check the "running" threshold in the serial log.
