# Wiring Guide — the Philco build

Pin numbers match `include/config.h`. If you change a pin there, change it here too. The board is
the Waveshare **ESP32-P4-WIFI6-DEV-KIT** or its sibling the **ESP32-P4-WIFI6-POE-ETH** (the same
on-board wiring, plus PoE): the same firmware and pins for both. **VERIFY every pin** against the
header pinout printed for your board before wiring.

## Block diagram

```
 Wall ── IoT Power Relay ─┬─ always on ── 4-outlet tap ─┬─ WiiM Amp Pro
        (one cord out)    │                             │    ├─ speaker wire ──► 2 × PA130-8
                          │                             │    ├─ sub out (RCA) ─► SVS 3000 Micro
                          │                             │    ├─ USB-A ◄── drawer USB socket
                          │                             │    └─ line in (RCA) ◄── turntable
                          │                             │       (later also the Si4732, via a relay)
                          │                             │
                          │                             └─ 12 V adapter (GST160A12)
                          │                                  └─ 4-pin DIN ─► KPJX power DIN jack
                          │                                       ├─ 12 V ──► 4 haptic knob motors
                          │                                       └─ RSD-60G-5 ── 5 V ──► ESP32-P4, LEDs,
                          │                                                      stepper, knob controllers
                          └─ switched by GPIO 32 ──► SVS 3000 Micro, turntable adapter

 ESP32-P4 ── Wi-Fi (or Ethernet) ──► WiiM (control), phone app and display, voice service
          ── I2C (GPIO 7/8) ──► MCP23017 (buttons, drawer, home), 4 knob controllers, INA219
          ── GPIO 20/21/22 ──► TMC2209 ──► 28BYJ-48 dial pointer
          ── GPIO 27 ──► 74AHCT125 ──► SK6812 chain (dial, drawer, back wall)
          ── GPIO 32 ──► IoT Power Relay trigger
          ── any free GPIO (set in the app) ◄── IR receiver
```

The WiiM and the ESP32 never connect by wire: the ESP32 controls the WiiM over the network.
Grounds: every module's GND goes to one point on the electronics board (star ground).

## Cables and connectors

| From → to | Cable / connector |
|---|---|
| Wall → IoT Power Relay | The relay's own NEMA 5-15 plug, through a strain-relief grommet |
| Relay's always-on outlet → power tap | T-Jon PS-421 steel 4-outlet block (parts list row 10), screwed to the board: the relay has only one always-on outlet, and both the WiiM and the 12 V adapter need it. Keep its lighted switch on |
| Tap → WiiM Amp Pro | The WiiM's own mains cord |
| Tap → 12 V adapter | A standard computer power cord, NEMA 5-15P to IEC C13, 1–2 ft (not included with the adapter; its inlet is C14) |
| Relay → SVS 3000 Micro, turntable adapter | Their own mains cords (switched outlets) |
| 12 V adapter → RSD-60G-5 and knob motors | The adapter's 4-pin locking DIN plug (KYCON KPPX-4P) into a **KYCON KPJX-4S-S** jack soldered at the edge of the electronics board (through-hole, right angle, 7.5 A per contact). The part already ordered (parts list row 9) is the panel-mount kind instead: a short extension with a flange-mount KPJX-PM-4S-type socket; mount the socket on a bracket, cut off the male end and wire its leads to the terminals. Either works; don't use 4-pin audio DIN sockets. Use both +12 V pins and both ground pins, 16–18 AWG to the converter's terminals; check the pinout on Mean Well's data sheet and with a meter first. A loose cable or temporary wiring is fine on the bench |
| RSD-60G-5 → 5 V loads | Screw terminals, 18 AWG (heavier to the LED strip) |
| Turntable → WiiM line in | Shielded RCA pair (preamp switch on LINE) |
| WiiM → 2 × PA130-8 | 16 AWG speaker wire, the WiiM's binding posts |
| WiiM sub out → SVS line in | Mono RCA |
| Drawer socket → WiiM USB-A | Panel-mount USB-A extension |
| TV → WiiM (optional) | Optical (Toslink) or HDMI ARC |
| ESP32 ↔ WiiM, phone, voice service | Wi-Fi, or Ethernet (RJ45) on the ESP32 board |
| ESP32 → IoT Relay trigger | 2 wires into the relay's green terminal block |
| I2C bus → MCP23017, INA219, knob controllers | JST-XH: 4 wires (3.3 V, GND, SDA, SCL); 5 to each knob (adds 12 V and 5 V, drops 3.3 V) |
| Buttons, drawer and home switches → MCP23017 | JST-XH pigtails, switch to GND |
| TMC2209 → 28BYJ-48 | The motor's JST-XH 5-pin lead (red wire unused after the bipolar mod) |
| 74AHCT125 → LED strip | JST-SM 3-pin (5 V, data, GND); 3-wire lead with slack at the drawer hinge |
| INA219 → turntable DC lead | A short barrel-plug adapter cable, so the original lead stays intact |
| IR receiver → ESP32 | 3 Dupont jumpers (5 V or 3.3 V per the receiver, GND, signal) |
| Si4732 (stage 2) | JST-XH 5-pin (3.3 V, GND, SDA, SCL, RST); a spare shielded RCA to the input relay |

## Power

| Rail | Source | Feeds |
|---|---|---|
| Mains | Digital Loggers IoT Power Relay, one cord out through a strain-relief grommet | Always on: WiiM Amp Pro, 12 V adapter (via a grounded 4-outlet tap). Switched: SVS 3000 Micro, turntable adapter |
| 12 V | Mean Well GST160A12-R7B, 11.5 A | The 4 haptic knob motor drivers (SimpleFOC Mini), the RSD-60G-5 |
| 5 V | Mean Well RSD-60G-5 DC-DC, 12 A, fed from 12 V | ESP32 `5V` pin, LED strip, TMC2209 `VM`, 74AHCT125 `VCC`, the 4 knob controllers |
| 3.3 V | ESP32 `3V3` pin | MCP23017 `VCC`, INA219 `VCC`, TMC2209 `VIO`, I2C pull-ups |

Run the MCP23017 and INA219 from **3.3 V**, not 5 V, so the I2C bus stays at 3.3 V.

**Budget (worst case):**

| Load | 5 V rail | 12 V rail |
|---|---|---|
| ESP32-P4 board, Wi-Fi transmitting | ~0.5 A (VERIFY) | |
| LED strip, firmware cap | 3.5 A | |
| Knob controllers (ESP32-C3), ×4 | ~0.4 A | |
| 28BYJ-48 via TMC2209, moving | ~0.2 A | |
| MCP23017, INA219, 74AHCT125 | < 0.01 A | |
| Knob motors, ×4, all pushing back at once | | ~4 A peak (VERIFY) |
| The RSD-60G-5 itself (≈4.6 A at 5 V, 88% efficient) | | ~2.2 A |
| **Total** | **≈ 4.6 A of 12 A** | **≈ 6.2 A of 11.5 A** |

Don't power the LED strip through the ESP32's USB port or its 5 V pin trace: run the strip's 5 V and
GND straight from the converter's output, with the 1000 µF capacitor across them at the strip.

## ESP32-P4 pin table

| GPIO | Connects to | Notes |
|---|---|---|
| 7 | I2C SDA → MCP23017, INA219, knob controllers (0x30–0x33) | 4.7 kΩ pull-up to 3.3 V if your boards don't have one |
| 8 | I2C SCL → same | Same |
| 20 | TMC2209 STEP | |
| 21 | TMC2209 DIR | Swap if the pointer moves the wrong way (or flip the motor's A/B coil wires) |
| 22 | TMC2209 EN | Active low; firmware handles it |
| 27 | 74AHCT125 input 1A | LED data, header pin 37 (was 45: on this board that pin switches the SD card's power) |
| 3 / 4 / 5 / 6 | I2S MCLK / BCK / LRCK / DIN | Music levels for the light effects |
| 32 | IoT Relay trigger `+` | Trigger `−` to GND |
| 33 | Spare | Was the passive sub's relay; not used with the powered SVS |
| 46 | MCP23017 `INTA` (optional) | Firmware polls; leave unconnected for now |
| 47 / 48 | Stage 2: Si4732 RESET / input relay | Leave free |
| 2 | Weather receiver (Si4743) RESET | With a 10 kΩ pull-down: it stays off the bus until the Si4732 is found |
| 23 | Weather receiver audio in (ADC) | Si4743 LOUT → 1 µF → GPIO 23, with 100 kΩ to 3.3 V and 100 kΩ to GND (mid-supply bias) |
| 26 | Audio switch select | Low: the Si4732 to the input relay; high: the weather receiver (the live broadcast) |
| 36 | Weather receiver (Si4743) clock | Header pin 23 → 33 Ω → Si4743 RCLK (pin 11). The chip has no crystal oscillator and won't start without it: the P4 sends 2 MHz from its own crystal (the chip divides it by 64; a 32 kHz clock would put a spur right on 162.400 MHz and birdies across the AM band). Keep the wire short, run it with a ground wire, away from the AM loop. 36 is a boot strap pin with a pull-up on the board; the RCLK input doesn't pull it low, so it's fine |
| 24 / 25 / 36 | Optional SDR build only: PCM5102A BCK / LRCK / DIN | Header pins 28 / 27 / 23. That build has no Si4743 (36 is the DAC's there, not the clock's). The DAC's input doesn't pull 36 low either. Leave 24 and 25 free otherwise |
| 35 | BOOT button (on the board) | Admin password recovery; shares the pin with Ethernet TXD1 (see the README's *Ethernet*) |
| IR receiver | Any free GPIO | Pick it in the app: **Setup → Controls → Remote control** |

**Don't use:** 0–1 (RTC crystal), 9–13 and 53 (the onboard codec and speaker amp), 14–19 and 54 (the
onboard Wi-Fi chip), 28–31, 34, 35 and 49–52 (the Ethernet port), 36 (a boot strap pin: the Si4743's
clock, or the SDR build's DAC), 37–38 (USB serial), 39–44 (the SD card) and 45 (the SD card's power switch). The
app's controls and lights editors won't offer these. Still free for
add-ons: 33 (once the spare is reassigned) and anything above not listed. GPIO 6 shares a spare 0 Ω
link with the Wi-Fi chip's IO2: fine as the turntable ADC's data input; remove the link if it misbehaves.

## Front panel

### Knobs, ×4

Each knob is a haptic controller (GM4108H-120T motor, MT6701 angle sensor, SimpleFOC Mini driver,
ESP32-C3; env `knob`, see the README's *Haptic knobs*). Each one gets five wires: **12 V and GND**
for the motor driver, **5 V** for the controller, and **SDA, SCL** for the bus (I2C addresses 0x30–0x33,
set per knob). Run the bus as one daisy chain. Each knob's push switch goes to the MCP23017 (below),
switch-to-ground.

### MCP23017

| MCP pin | Board label | Connects to (other side to GND) |
|---|---|---|
| 0 | GPA0 | Button 1 Power |
| 1 | GPA1 | Button 2 AM |
| 2 | GPA2 | Button 3 SW |
| 3 | GPA3 | Button 4 FM |
| 4 | GPA4 | Button 5 Phono |
| 8 | GPB0 | Volume knob push |
| 9 | GPB1 | Treble knob push |
| 10 | GPB2 | Bass knob push |
| 11 | GPB3 | Tuning knob push |
| 12 | GPB4 | Drawer microswitch (closed = drawer shut) |
| 13 | GPB5 | Dial home microswitch (closed = pointer at left end) |
| 14 | GPB6 | Stage 2.5: mains sense (the main 5 V through a 10k/20k divider; see Power cut below) |
| 15 | GPB7 | Stage 2.5: the optional AM/FM speaker amp's enable (an **output**) |

**GPA7 and GPB7 (pins 7 and 15) can't be inputs.** Microchip's MCP23017 datasheet (revision D, 2022)
made them output-only: read as inputs they can upset the I2C bus. The firmware drives both low unless
something uses them as outputs, and ignores a button wired to either. Buttons 1–7 fit on GPA0–GPA6.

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
| VM | 5V rail (from the RSD-60G-5) |
| GND (next to VM) | GND, with a 100 µF capacitor across VM–GND at the module |
| VIO | 3.3V |
| GND (logic side) | GND |
| STEP / DIR / EN | GPIO 20 / 21 / 22 |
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
ESP32 GPIO 23 ──► 74AHCT125 pin 2 (1A)
                  74AHCT125 pin 1 (1OE) ── GND
                  74AHCT125 pin 3 (1Y) ── 330 Ω ──► strip DIN
                  74AHCT125 pin 14 (VCC) ── 5V, pin 7 (GND) ── GND
                  Unused OE pins (4, 10, 13) ── 5V; unused inputs (5, 9, 12) ── GND
Strip 5V ◄── 5V rail (thick wire straight from the RSD-60G-5 output terminal)
Strip GND ◄── GND
1000 µF electrolytic across strip 5V/GND at the strip's input (stripe = GND)
```

Keep the data wire from the 74AHCT125 to the strip short (under ~30 cm). One chain runs dial
(shortwave scale, then AM scale) → drawer (a 3-wire lead with slack at the hinge) → back wall
(left side, top, right side) → floor glow (later). Set the counts in the app, **Setup → LED layout**
(the plan: 29 / 29 / 8, back wall 0 / 78 / 0), then **Hardware test → LEDs → one by one** to check
each count and direction. The firmware caps the strip at 3.5 A and dims evenly above that.

## Power control and audio

### Digital Loggers IoT Power Relay

| Relay terminal | Connects to |
|---|---|
| Trigger `+` | ESP32 GPIO 32 |
| Trigger `−` | GND |

Outlets: **always on** → WiiM Amp Pro and the 12 V adapter (through the 4-outlet tap). **Normally off**
(switched) → SVS 3000 Micro, turntable adapter. Set the SVS to stay on whenever it has power (not
auto-standby), if its settings offer that.

### INA219 (turntable running sensor)

Wire it in series with the turntable adapter's **positive** DC lead:

```
Turntable adapter + ──► INA219 VIN+ ──(shunt)── VIN− ──► turntable DC jack +
Turntable adapter − ─────────────────────────────────► turntable DC jack −  (and to INA219 GND)
```

The INA219's GND must share ground with the turntable supply. Make a short barrel-plug adapter cable
so the original lead stays intact.

### Audio (no ESP32 involvement)

- Turntable RCA out (preamp switch on **LINE**) → WiiM **Line In** (shielded RCA). In Stage 2 a relay on
  GPIO 48 chooses between the turntable and the Si4732 here.
- WiiM speaker terminals → 2 × Dayton PA130-8 (16 AWG).
- WiiM **Sub Out** → SVS 3000 Micro line input (short RCA). The WiiM does the crossover (start at 80 Hz);
  set the Micro's own crossover to bypass/LFE in the SVS app.
- Drawer USB-A socket → short extension → WiiM USB-A.
- Optional: a TV into the WiiM's optical or HDMI ARC input (then pick it in **Setup → Settings → TV and
  other inputs**).

### Ethernet (optional)

A network cable into the ESP32 board's RJ45 port is used instead of Wi-Fi when it's plugged in. Nothing
to wire beyond the cable.

## Noise and layout tips

- Keep the stepper motor leads, knob motor leads and LED strip leads away from the RCA cables. Cross
  them at right angles if they must meet.
- One star ground on the electronics board. Don't loop ground wires around the cabinet.
- The WiiM and the 12 V adapter are the main noise sources; they matter more in Stage 2 (AM reception)
  than now.

## Stage 2 provisions

Leave a 5-pin JST-XH header near the electronics board, wired now:
`3V3, GND, SDA (GPIO 7), SCL (GPIO 8), RST (GPIO 47)`. Also run a spare shielded RCA cable from the
board area to the WiiM, and leave GPIO 48 free for the radio/turntable input relay. The weather
receiver (Si4743, SEN low → I2C 0x11; the Si4732's SEN high → 0x63) shares the I2C header and needs
GPIO 2 (reset), 23 (audio), 26 (the audio switch) and 36 (its 2 MHz clock); see the pin table.

## Power cut: the cabinet battery (Stage 2.5)

The design is `claude/outage-mode.md` in the project; the firmware is `src/outage.cpp`. Tick **Setup →
Power cut → Backup battery fitted** once this is wired; until then the firmware ignores it.

```
LiFePO4 mini UPS 12 V ─► INA219 (0x41) VIN+ ─shunt─ VIN− ─► DDR-15G-5 ─► core 5 V ─┬─► P4 board 5 V header pin (not its USB-C)
                                                                                     └─► transfer relay NC
main 5 V (RSD-60G-5) ─┬─► transfer relay coil (input tied on) and NO
                      └─► 10 kΩ ─┬─► MCP23017 GPB6 (pin 14)
                                 └─ 20 kΩ ─► GND
transfer relay COM ─► LED strip 5 V and the 74AHCT125
```

- **DDR-15G-5:** its output is isolated: tie its 0 V to the common DC ground at one point.
- **INA219 for the battery:** bridge its A0 jumper (address 0x41; the turntable's stays 0x40). Power it
  from 3.3 V like the other.
- **Mains sense:** 10 kΩ from the main 5 V to GPB6, 20 kΩ from GPB6 to ground (3.3 V with the mains in,
  0 V without).
- **The knob controllers** go behind an Adafruit TCA4307 hot-swap buffer (main bus on its input side,
  powered from 3.3 V): unpowered in a power cut, they'd otherwise hold the bus low and cut off both
  receivers and the MCP23017.
- **The alert speaker:** the 8 Ω 2 W speaker that came with the P4 board, in its speaker connector
  (MX1.25, 2-pin), behind the grille cloth. It plays the alert tone and the live weather broadcast in a
  power cut. The board's ES8311 codec and amp use GPIO 9–13 and 53 (all on the board).
- **AM/FM in a power cut (optional):** a PAM8302 on the audio switch's output with its own small
  speaker; its SD pin to GPB7. Tick **Radio speaker for power cuts** in Setup → Power cut.

In a power cut the firmware holds the stepper's STEP/DIR/EN, the IoT relay trigger, the sub relay and
the input relay low (they feed parts that are dark), stops talking to the WiiM and the knobs, caps the
strip at 800 mA, and any key turns the emergency light on or off (or silences an alert that's sounding).

## Bench bring-up order

1. ESP32 alone over USB: flash, check the serial log, open the web app.
2. 12 V adapter and RSD-60G-5: check 5.0 V at the converter before connecting anything.
3. MCP23017 + one button: confirm each press registers once.
4. One haptic knob on the bus: detents and push, then the other three.
5. LED strip through the 74AHCT125: every lighting state from the app, then LEDs one by one.
6. TMC2209 + motor + home switch: homing, then moves from the app's tuning slider.
7. WiiM over Wi-Fi: volume, mute, play a stream from the station editor; then the sub and the speakers.
8. IoT relay: the SVS and turntable outlets switch with the radio.
9. INA219 on the turntable lead: check the "running" threshold in the serial log.
10. Optional: a network cable, and look for `ethernet: up` in the log. With a saved Wi-Fi network
    the port starts about two minutes after power-on (BOOT shares its pin, and the admin recovery
    window comes first); with none it starts at once. On the PoE board, a PoE switch can power the
    radio's controller through the same cable (fit Waveshare's PoE module).
