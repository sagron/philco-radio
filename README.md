# Shantyman — controller firmware for a Philco radio refit

ESP32-P4 firmware (Waveshare ESP32-P4-WIFI6-DEV-KIT or ESP32-P4-WIFI6-POE-ETH) for a 1946 Philco 46-1209 radio-phonograph console rebuilt with modern
hardware: WiiM Amp Pro, Fosi TP-02 sub amp, AT-LP70X turntable, the original pushbuttons
and knobs, a motor-driven dial pointer and RGBW dial lights.

**Stage 1 (this code):** the AM, SW and FM buttons and the tuning dial play internet streams.
Each dial frequency maps to a station in a table you edit from your phone: local AM/FM
stations at their real frequencies, international broadcasters on shortwave picked by UTC time.
**Stage 2:** a real Si4732 receiver slots in behind the same dial and buttons (firmware ready,
`src/tuner.cpp`): found on the I2C bus at start-up (reset on GPIO 47), its audio into the WiiM's line
in through a relay on GPIO 48 (on = receiver, off = turntable). The knob tunes it directly, with real
static between stations; your station list and the local list still name what's there, FM stations
add their own RDS name (and on the screens the song from their RDS RadioText, plus the programme type such as "Classic Rock"), and the app shows signal bars and stereo. Each band plays over the air or as
streams (Setup → Stations → Over the air or streams); a band on streams plays over the air while the
internet is down. **Find stations** scans a band (about 15 s; shortwave's broadcast bands 30 s) and
lists what the receiver picks up where you are, with signal bars and names from your lists, to tune
with one tap; the tune knob's next-station press stops on them too. Without the receiver nothing
changes.

## What's here

| Path | What it does |
|---|---|
| `lib/core/` | Pure C++ logic, unit-tested on a PC: station matching and shortwave time windows, dial calibration, button tap/hold, power sequencing, controls and knob maps, lights and effects, guest codes, roles and the commands each may send, SSDP parsing, URL helpers |
| `src/main.cpp` | Setup and the main loop |
| `src/commands.*`, `src/panel.*` | Actions shared by the front panel, the app and voice; what each panel control does |
| `src/radio.*`, `src/tuner.*` | Streamed radio (settle timer, snap-to-station, static between stations) and the Si4732 receiver |
| `src/net_task.*`, `src/wiim_client.*` | Background task for WiiM (LinkPlay) calls, and the WiiM HTTP API |
| `src/library.*` | Media servers (DLNA) and the USB drive: browsing, playing, and noticing them come and go |
| `src/moods.*`, `src/light_scenes.*`, `src/lights.*` | Moods (lights, sound, volume and music in one), lighting scenes, the LED strip |
| `src/secure/` | The HTTPS front end: accounts, sessions, guests, password re-confirm, certificates |
| `src/guest_links.*` | Guest QR codes (new each time) and saved guest links |
| `src/web.*` | The inner web server: WebSocket live sync, REST API, backups, setup portal |
| `src/settings.*`, `lib/core/settings_registry.h` | Every saved setting and file and what happens to it in updates and backups; saving files whole; the backup file, the radio's own copy, format steps ([docs/SETTINGS.md](docs/SETTINGS.md)) |
| `src/mem.*` | How the code asks for memory and what happens when there isn't enough: buffers on the heap, never big ones on a task's stack (the build fails on a function that takes over 3 KB of one) |
| `src/cloud.*` | The radio's side of voice control (AWS IoT) |
| `src/ha.*` | Home Assistant (MQTT discovery) |
| `src/announce.*` | Spoken announcements of the source and band |
| `src/sdcard.*`, `src/storage.*`, `src/downloads.*` | The SD card (FAT32 and exFAT), where downloads live, and downloading extra voices |
| `src/inputs.*`, `src/knobs.*`, `src/ir.*` | Buttons, switches, haptic knobs, IR remote |
| `src/dial.*`, `src/power.*` | Stepper dial pointer; power relay, sub relay sequencing, platter detection |
| `data/` | The phone app (`index.html`), the now-playing display (`display.html`), setup page, voice clips: flashed to LittleFS |
| `cloud/` | The voice service (AWS Lambda), shantyman.app on Cloudflare, and their setup scripts (`cloud/README.md`) |
| `tools/` | Announcement clips and the voice library, station lists, firmware signing, the CI headroom report, the settings check |
| `docs/WIRING.md` | Pin-by-pin wiring, power budget, bring-up order |
| `test/host/` | `make -C test/host` runs the core tests with g++ |

## Hardware note: I/O expander

The board's 40-pin header doesn't have enough free pins for every button, switch, relay
and the Stage 2 radio. **Add an MCP23017 I/O expander breakout** (I2C, about $8) for the
5 pushbuttons, 4 knob pushes, drawer switch and home switch. The knobs themselves are the haptic
knob controllers on the I2C bus (see *Haptic knobs*).

## Pin map (`include/config.h`)

| Function | GPIO |
|---|---|
| I2C SDA / SCL (MCP23017 0x20, INA219 0x40 and the battery's 0x41, knob controllers 0x30–0x33, the board's codec 0x18) | 7 / 8 |
| MCP23017 INT | 46 |
| Stepper STEP / DIR / EN (TMC2209) | 20 / 21 / 22 |
| LED data (via 74AHCT125) | 27 |
| I2S MCLK / BCK / LRCK / DIN (music levels for the lights) | 3 / 4 / 5 / 6 |
| IoT Power Relay trigger | 32 |
| Sub speaker relay | 33 |
| Reserved: Si4732 reset / input relay (Stage 2) | 47 / 48 |
| Weather receiver (Si4743): reset / audio in (ADC) / audio switch | 2 / 23 / 26 |
| BOOT button (admin password recovery) | 35 |

**Every pin is marked VERIFY** — check them against the Waveshare header pinout on the bench
before wiring. The board's own parts take 0–1, 9–19, 28–31, 34–45 and 49–54 (Wi-Fi chip, Ethernet,
codec, SD card and its power switch, USB serial, RTC crystal); `docs/WIRING.md` has the full list.

MCP23017: A0 Power, A1 AM, A2 SW, A3 FM, A4 Phono, B0–B3 encoder pushes (Vol, Treble, Bass,
Tune), B4 drawer switch, B5 home switch. All wired switch-to-ground (internal pull-ups). B6 is the
mains sense and B7 the outage speaker amp's enable (Stage 2.5, below). A7 and B7 are output-only on
the MCP23017 (Microchip's datasheet, rev D, 2022), so no button may be wired to them.

## First-time setup

1. Install [VS Code](https://code.visualstudio.com/) + the **PlatformIO** extension (or `pip install platformio`).
2. Optional: `cp include/secrets.example.h include/secrets.h` and fill in first-boot defaults.
   Without it, the radio starts its own WiFi network **Shantyman-Setup**: join it from your phone
   (or scan `docs/setup-wifi-qr.png`, also for a sticker on the back) and the setup page opens. After *Connect* the radio joins your Wi-Fi with the setup network still up, and the page shows its real address (`https://<IP>`, plus `<name>.local`) before the radio restarts, so nobody has to rely on `.local` names working. If the phone gets dropped while the radio switches channels to join (it starts the setup network on the strongest nearby network's channel to make that rare), rejoining Shantyman-Setup shows the address, and while it's on the radio reports its address to the voice service at start-up, when the address changes and then hourly: a phone on the same home connection opens `https://find.shantyman.app` (QR: `docs/find-my-radio-qr.png`) to get a button for it. Only private addresses are kept, 2 hours after the last report, with only the radio's .local name; unticking *List the radio on Find my radio* on the setup page, or turning *Find my radio* off in the app (Setup, Network), takes it off at once and stops it reporting. The page goes by the address the request really comes from (set by AWS from the connection), so knowing your public IP doesn't let anyone look you up. **A new DHCP address** is handled: the radio makes a new self-signed certificate for it (a Let's Encrypt or uploaded one is kept), mDNS follows by itself, the WiiM is found again if *its* address moves, Alexa/Google/Home Assistant connect outward so don't care, Find my radio has the new address within a minute, and admins get a notice — bookmarks, home-screen icons, wall displays and printed guest cards still point at the old number, so reserve the radio's address in the router. A page opened by number that loses the radio for 30 s asks Find my radio where *this* radio (by its random 128-bit id) is now, and goes there if it's on the same home connection at a different number (it waits through a restart or power cut, since the number is the same or nothing is found); the new number is a new site to the browser, so it asks to sign in again. The setup page does the same if the phone drops onto the home Wi-Fi. Give the WiiM a DHCP reservation in
   your router. If the saved WiFi never connects within 45 s of boot, the setup network opens again.
   Once the radio has been set up, the setup network (which has no password and can change the
   Wi-Fi) only opens again after the recovery hold (below) within 2 minutes of switching on — so someone nearby can't knock the radio off your Wi-Fi and point it at theirs.
   Use that after changing your router or Wi-Fi password.
3. Plug the board into its **USB** port and flash both parts:
   ```
   pio run -t upload        # firmware
   pio run -t uploadfs      # web app + data files
   ```
   That's for the POE-ETH board (32 MB of flash). The DEV-KIT has 16 MB: add `-e shantyman-16mb` to both.
4. Open `https://shantyman.local`. The first visit asks you to create the admin account (see
   *Accounts, profiles and HTTPS* below); the browser warns about the self-signed certificate
   until you trust it or install your own. The name is yours to change
   in the app (Setup → Name on the network), e.g. `shantyman` for `http://shantyman.local`. On Android, use the IP from the
   serial monitor if `.local` doesn't resolve. "Add to Home Screen" makes it an app.
5. Later updates over Wi-Fi, over HTTPS (the P4 opens no port but 443): make a token in the app
   (Setup → Firmware → *Laptop uploads*), `export SHANTYMAN_UPDATE_TOKEN=…`, then
   `pio run -e shantyman-ota -t upload` (and `-t uploadfs` for the web files — your stations, accounts,
   profiles and certificates are kept). With the self-signed certificate, add
   `export SHANTYMAN_CURL_OPTS="--cacert radio.pem"` (the radio's certificate saved from the browser);
   with a Let's Encrypt certificate nothing extra is needed.

## Bench check before trusting the firmware (plan Phase 3.5)

Try these from a laptop browser on the same network (accept the certificate warning) and note
which work. Commands marked **VERIFY** in `src/wiim_client.h` depend on the results.

```
https://<wiim-ip>/httpapi.asp?command=getPlayerStatus
https://<wiim-ip>/httpapi.asp?command=setPlayerCmd:vol:20
https://<wiim-ip>/httpapi.asp?command=setPlayerCmd:mute:1
https://<wiim-ip>/httpapi.asp?command=setPlayerCmd:switchmode:line-in
https://<wiim-ip>/httpapi.asp?command=setPlayerCmd:switchmode:bluetooth
https://<wiim-ip>/httpapi.asp?command=setPlayerCmd:switchmode:udisk
https://<wiim-ip>/httpapi.asp?command=MCUKeyShortClick:1
https://<wiim-ip>/httpapi.asp?command=setPlayerCmd:play:<percent-encoded stream URL>
```

Record the `mode` value `getPlayerStatus` reports for Bluetooth, line-in, USB and network
playback. The firmware assumes 41 = Bluetooth.

Also record what `getPlayerStatus` reports as `status` while a stream starts, plays, and when
you give it a dead URL (`setPlayerCmd:play:http://example.invalid/x.mp3`). The stream fallback
assumes `play` once a stream is going and `stop` when it fails.

## Hardware test

App → Setup → **Hardware test** switches the radio off and turns the app into a bench tester:

- every knob shows its detent count (+ clockwise) and every button, the drawer switch and the
  pointer home switch light up while pressed or closed, with press counts;
- the dial lights show white, red, green, blue, each zone, or one LED at a time (checks the
  LED count and which end is first);
- the IoT relay outlet and the sub speaker relay can be switched directly (outlet first, wait a
  few seconds, then the sub);
- the pointer can be sent home, to either end or the middle;
- controller diagnostics: firmware version, MCP23017 and INA219 found, turntable current, WiiM
  and internet reachable, WiFi signal, free memory, and why it last restarted (a brownout
  there means the power supply is dipping).

The test ends from the app, when the page closes, or after 10 minutes without app activity.

## Dial calibration

App → **Dial calibration**: pick a band, nudge the pointer onto a printed mark with the arrow
buttons, type that mark's frequency and tap **Record**. Do both ends and a few marks in between
for each band, then **Save** (stored in `/calibration.json`).

## Adding stations

In the app's **Stations** section: pick a band, search Radio Browser by name or call sign,
preview with ▶, tap **Use**, enter the frequency (and UTC on-air windows for shortwave),
**Add**, then **Save stations to radio**. Stations that only play in their own app: save
them as a WiiM preset in the WiiM Home app and enter the preset number instead.
**Pick from WiiM presets** in the add-station form reads the presets saved on the WiiM
(name and service) and fills in the number for you. This is also how signed-in services
(SiriusXM, Pandora, Amazon Music…) get onto the dial: sign in and save the preset once in
WiiM Home, then everything else happens in this app.

**Shortwave from EiBi:** download the season's CSV from [EiBi](http://www.eibispace.de/)
(e.g. `sked-b26.csv`), then in the app use **Import shortwave schedule**, tick broadcasters and
**Add**. Each time slot becomes a station with its UTC window. Their streams are found by name
search at play time; use **Find stream** on each to pin the exact stream, then save.

The radio follows every EiBi scheduling rule (`lib/core/calendar.cpp`, mirrored in the app):

| EiBi says | Plays |
|---|---|
| blank | every day |
| `Mo-Fr`, `Sa,Su`, `SaSu`, `We-Mo`, `1245` (1 = Mon) | those weekdays |
| `1.Sa`, `3.Mo` / `Last7` | the n-th / last such weekday of the month |
| `15Sep` | that date only |
| Start/Stop dates (e.g. `2412`–`2612`, Nov–Feb windows) | only between them |
| persistence 4 / 5 / 8 | winter only / summer only / inactive (dropped) |
| `Ram` / `Haj` | during Ramadan / the Hajj days (8–13 Dhu al-Hijjah) |
| `alt`, `harm`, `imod`, `spur`, `RSHD` | never (not a regular broadcast) |
| `irr`, `test` | as listed; EiBi can't say when they're actually on |

Days and dates are UTC and belong to the day a slot starts: a Saturday 23:00–01:00 slot still
plays at 00:30 UTC Sunday. Ramadan and Hajj use the tabular Islamic calendar, which can differ
by a day from the moon-sighting dates a country announces.

You only import once. The radio keeps those broadcasters current by itself (`src/sked_update.cpp`):
once a day, while it's switched off (or after 48 h regardless), it asks eibispace.de whether the
season's file (`sked-a26`/`sked-b26`…, picked from the date) changed since last time, downloads it
only if so (~1.5 MB, parsed line by line), and replaces each picked broadcaster's slots with the
current ones, keeping its name and stream. A broadcaster that's dropped out keeps its old slots
and shows "no longer in the EiBi schedule" in the app. **Stations → Shortwave schedule updates**
has the status, an on/off switch and **Check now**. Failed downloads retry after 3 hours.

## Streams that stop working

When a station plays, the radio tries, in order: the stream you pinned, the stream that last
worked, the Radio Browser station by ID, then up to four Radio Browser search results, until the
WiiM reports it's playing (`src/net_task.cpp`). The stream that works is remembered, so a
fallback found once is used first next time; the app notes when a backup stream is playing.
A station whose streams all fail is flagged in the station list, with **Find stream** to fix it.

Once a week, while the radio is off, every station's stream is checked from the radio itself
(server answers with audio rather than an error or a web page). Results only count when the
internet is up. The result is the **Streams** line at the top of the station list (with **Check**);
the weekly check is switched on or off in Setup → Settings.

## Tuning feel

The WiiM plays one source at a time, so static can't be mixed under a station. Instead:
between stations the static plays at about half the listening volume and gets quieter as the
pointer nears a station; tuning off a station dips it out quickly; a new station starts quiet
and fades up over 1.5 s once it's actually playing. All volume changes go through
`src/audio_fx.cpp`, which keeps the listening volume itself untouched.

## When the internet is down

The radio checks a tiny Google "204" page every minute (every 15 s while it's down). With WiFi
up but no internet, the radio plays the static clip it serves itself, the dial glows dim and
wavering, and the app says so. When the internet returns it retunes on its own.

## Wake to radio

Setup → **Wake to radio**: time, days, station (band and frequency, or the band's last
frequency), volume and how slowly it rises. It sets a one-hour sleep timer when it goes off,
and does nothing if the radio is already on. The time zone is picked from the phone the first
time the app opens (or chosen in the list); the clock itself stays UTC for the SW schedules.

## Backup and restore

Setup → **Backup** downloads one JSON file with everything the radio would need to be set up
again: stations, dial calibration, controls, accounts (salted password hashes) and profiles,
lights, moods, weather alerts, guest links, the certificate and every setting
(`GET /api/backup`). **Restore from file** puts it back (`POST /api/restore`) and restarts the
radio. Keep the file private. Restoring it signs everyone out.

Not included: the Wi-Fi name and password, the Home Assistant access token, the upload tokens and
your recordings (keep your originals). Updates keep all of them.

Every setting the firmware saves is listed as backed up, kept across updates but not backed up,
or safe to lose, and CI fails a build that saves one that isn't listed. Settings survive updates
and USB flashes of the web files (the radio keeps its own copy). How that works, and the rules for
changing how a setting is saved: [docs/SETTINGS.md](docs/SETTINGS.md).

## Firmware updates

There are two channels (Setup → **Firmware** → *Update channel*):

- **Development:** every push to `main` builds and publishes a GitHub pre-release named `dev.<commit
  count>` (`dev.57`); the newest 10 are kept. A radio running a development build follows this
  channel unless it's set otherwise. A build made on a laptop is `dev.<count>+<commit>`, so the radio
  offers only builds of later commits.
- **Stable:** open the repo on GitHub → **Actions** → **build** → **Run workflow** and enter a version
  like `v0.2.0` (or push a tag of that name).

Either way CI publishes `firmware.bin` and `littlefs.bin`. The radio downloads each whole into
memory and checks it before writing anything; if the connection breaks part way, it picks up where
it stopped (up to 4 tries). The radio checks its channel a minute after
starting and then every 6 hours (Setup → **Firmware** shows it). Only a newer build of the channel
it's already running installs by itself; moving to the other channel is offered but waits for a tap,
so a radio never goes back to an older version on its own. The download is
HTTPS with the certificate checked against Mozilla's root list (`include/ca_bundle.h`, built by
`tools/gen_ca_bundle.py`). Installing writes the web files, puts your settings files back
(see [docs/SETTINGS.md](docs/SETTINGS.md)), writes the firmware and restarts. The version shown is the
tag for stable releases, `dev.<count>` for development builds and `dev.<count>+<commit>` for laptop builds (`tools/version.py`).

The first install has to be over USB (a new board has no firmware); after that the radio keeps
itself up to date. It checks its channel every 6 hours and, with *Update automatically*
on (the default; Setup → Firmware), installs a newer build of that channel by itself between 3 and 5 am local time
while the radio is off — your settings, stations, accounts and certificates stay. Turn it off to
update only when you tap *Update*. A release that fails to install isn't retried automatically.
The radio installs the release's `firmware.bin` and `littlefs.bin` (the web files).

**If an update goes wrong** the radio goes back by itself: a new version runs on trial until it
has been online for a minute; three failed starts (crashes, or 10 minutes without getting online)
and it switches back to the version it had, says so at the top of the app and on the display, and
won't install that release again by itself.

**Checksums and signed releases.** Every release carries a SHA-256 for each file (a `.sha256`
file next to it, plus GitHub's own asset digest). The radio downloads the whole file, refuses it
unless it matches (a cut-off or garbled download is never installed), and after writing reads the
flash back and checks it again, trying once more before giving up and staying on the old version.
To also sign them with your own key, run `tools/make_signing_key.sh` once (needs `openssl` and `gh`):
it stores the private key as the GitHub secret `SHANTYMAN_SIGNING_KEY` (keep the `.pem` it leaves
somewhere safe and offline) and writes the public key into `include/release_key.h` — commit that.
From then on the release build signs every file and the radio refuses unsigned or wrongly signed
ones, so even someone who got into the GitHub account couldn't push firmware to it.
Laptop uploads (`pio run -e shantyman-ota -t upload`, over HTTPS with the upload token) are only for
trying unreleased builds; the upload script sends the image's SHA-256 and the radio discards an
upload that doesn't match it.

## Controls (configurable)

Shantyman fits whatever controls a build has. Each of up to **8 buttons** can be wired to the
button board (MCP23017) or straight to a controller pin; each of **4 knob slots** is a haptic knob, a
rotary encoder (any two GPIO 0–31) or a **slider/potentiometer** on an analog pin (it sets a level
directly: volume, tone, brightness, band, or a position across the band like a dial); and up to
**6 touch buttons** show on the display (tap, or hold for a second action). Every control gets a
name (as it's labelled on your build) and an action, and **per-mood changes** let a control do
something else while a mood is on (the volume knob sets the lights' brightness at a party). Actions
now include play/pause, volume up/down, a particular mood, next/previous mood and lights on/off;
knobs can also turn through the moods or set the lights' brightness. Layouts to start from: buttons
and four knobs, the classic radio (Philco 46-1209), one knob and a power button, touchscreen only.
New wiring restarts the radio (pins are set up at start-up; pins in use elsewhere are refused).

**Infrared remote**: any remote (a spare TV remote, a cheap universal one) through an IR receiver
module (TSOP38238, VS1838B: 3.3 V, ground, output to a free pin). Enter the pin, save, then tap
Learn a button and press it on the remote; give it a name, a Press action and, if you like, a Hold
action. Up to 24 buttons. A button with a Hold action does its Press action when let go and its Hold
action once held (1.5 s; 3 s for Bluetooth pairing, 10 s for restart); one without acts the moment
it's pressed, and volume and station buttons repeat while held. Buttons can change per mood like
other controls. NEC,
Samsung, Sony and Philips RC5 remotes are decoded exactly (`lib/core/ir_decode.h`); others are
recognised by their timing pattern.

**The radio's own remote.** Infrared, because the radio already speaks it: no pairing,
it answers at once, batteries last years, and the receiver hides behind the grille cloth (IR passes
through speaker cloth; check the spot on the bench). In two steps:

1. **Now: the Apple Remote** (the aluminium one, A1294; used, about $10–20). Seven buttons, a
   metal body that suits the cabinet, and NEC codes the radio decodes. Starting layout: up/down =
   volume, left/right = previous/next station, centre = next band (AM → SW → FM), Menu = next
   mood, Play/Pause = play/pause; held: Play/Pause = power, centre = favorite, left/right =
   previous/next mood, Menu = Bluetooth pairing. Setup → Controls → **Set up an Apple Remote** asks
   for its seven buttons in turn and fills that in (each Apple Remote adds its own pairing number
   to its codes, so they can't be built in). Per-mood changes then make it a different remote in each mood (at a party,
   up/down set the lights' brightness).
2. **Later: a Shantyman remote** built to match the cabinet (walnut or cast resin, keys like the
   front panel's: AM, SW, FM, Phono, Bluetooth, Mood, volume). Inside, a small low-power chip sends
   NEC codes through an IR LED, so the radio learns it like any other remote and needs no new code.
   Its keys can follow the control layout (Modern or Original 1946).

A Bluetooth remote was ruled out for now: Bluetooth goes through the Wi-Fi co-processor, which is
already the radio's least reliable part. A Wi-Fi remote was ruled out too: waking up and joining
the network takes seconds per press.

Setup → **Controls** sets what each pushbutton ("key", up to 8, numbered left to right on MCP
pins 0–7) does on a tap and on a hold, and what each knob does when turned, pushed and held
(`lib/core/controls.cpp`, saved as `/controls.json`, included in backups). The default suits
the panel's 6 unlabelled keys and 4 knobs: Power (hold 10 s = restart), AM, SW, FM (hold =
favorite), Phono (hold = My music), Bluetooth (hold = pair a phone); volume (push = mute, hold 3 s = pairing), treble (push and turn = sound profile), bass,
tuning (push = next station). Other actions include AM ⇄ FM on one key, cycling the bands, a
fixed station on a key (like Philco's original preset keys), Bluetooth, sleep-timer cycling and
previous/next station. The drawer switch → Phono can be turned off.

## Accessibility: spoken announcements

Settings → System → **Accessibility** → "Announce mode changes": the WiiM plays a short clip
("A.M. Radio", "Phonograph"…) before the new mode starts (about 2 s), optionally also when
switching on. "Announce other changes" adds power on and off, sound off and on (muting), volume up
and down (once the knob or keys stop), the sleep timer, Bluetooth pairing, the lights and restarting;
what was playing starts again after the clip. Changes the radio makes by itself say nothing: an alert
or the alarm switching it on, the sleep timer running out, a cast ending. Station and tuning
announcements are still to come. Every announcement plays at **Announcement volume**, whatever the
listening volume, and is heard even when the radio is muted: what's playing is muted first, the clip
takes over the amp and is unmuted, then the listening volume and mute come back before the music does
(`src/announce.cpp`; the order needs checking on the bench). A clip that doesn't exist yet is skipped.
**Voice** picks the announcer and plays a sample. Two voices ship on the radio, both
made with ElevenLabs (`tools/gen_elevenlabs.py`) and each saying every mode, change and weather alert
itself: *Radio hostess (1940s)*, the default, and *British announcer (1940s)*, about 1.3 MB together
(`data/announce/<voice>/`). Every clip is equally loud, so one announcement volume suits them all. They were made on ElevenLabs' free plan, which is for non-commercial use
and asks for the credit, so their names carry "elevenlabs.io"; radios that are sold need them remade
on a paid plan. A radio set to one of the voices built in before (Kokoro, or the robot) moves to the
default. The radio serves the chosen clip at `/announce/<id>.mp3`. Upload your own MP3 for any phrase
(up to 400 kB); a recording takes the place of that phrase in every voice and is kept across firmware
updates. More voices can be downloaded (next section); anything a downloaded voice leaves out, such as
weather alerts, comes from the default voice.

**Frequency readings** (for station and tuning announcements, which aren't wired up yet). The radio
reads a frequency the way a broadcaster does: "ninety-eight point seven F.M.", "one oh one point one
F.M.", "fourteen forty A.M.", "seven hundred A.M.", "nine point five eight five megahertz"
(`lib/core/spoken_numbers.cpp`, host-tested; `tools/spoken_numbers.py` is the same rules for the
tools). It joins each reading from short units: 77 cover every frequency on the three bands. A unit is
never recorded on its own. Units are cut out of whole readings, so each keeps the inflection of its
place: a word first, in the middle, or last before the band tag is a different unit
(`first-98`, `mid-point`, `last-7`, then `tag-fm`). `gen_elevenlabs.py script --clips numbers` gives one
take's script, 48 readings that between them hold every unit. `gen_elevenlabs.py units --take … --words
… --out data/announce/<voice>` cuts takes into units by the generation's word timings, at the quietest
point near each boundary and with a 4 ms fade. It keeps the most typical cut of each unit across takes,
and `--preview` writes sample readings to listen to. Units are 16-bit mono WAV at 16 kHz (the polish
cuts everything above 8 kHz) so joins are sample-exact; MP3 would leave a gap at each one. The radio
joins a reading for each request, at `/announce/f-fm-98700.wav`. It uses the chosen voice if that voice
has every unit, where a missing unit may be covered by the same word from another place or by tens
plus digit; otherwise it uses the default voice, so a reading never mixes two voices. Setup ›
Accessibility › **Station number** plays the dial as the voice reads it. The built-in voices don't
have units yet. They'll be about 0.7 MB a voice, which fits the 32 MB board easily; the 16 MB board
may only have room for one voice's set.

## SD card and downloads

The board's microSD slot holds **downloads**: extra announcer voices now, other sound packs later.
FAT32 and exFAT both work, so cards over 32 GB work as they come. The radio finds a card at start-up,
or press **Look for a card** under Setup → **Downloads**. Press **Eject** before taking it out.
**Erase…** formats it: FAT32 up to 32 GB, exFAT above. It asks for your password again.

Without a card, downloads go to a 13 MB space in the radio's own flash. That's on the 32 MB POE-ETH
board; the 16 MB DEV-KIT has none, so it needs a card. Firmware and web-file updates never touch
either place. The built-in voices, the weather clips, the app and the displays' own effects and scenes
stay in the web files as before. Scene videos are downloaded by each display itself (Display
settings › Scenes), not by the radio.

Setup → **Downloads** (admins) lists what the library offers, with **Download**, **Update** (when a
newer version is out) and **Remove**. Downloaded voices join the announcer's voice list. Every file
is checked against the size and SHA-256 in the library's catalog before it's kept. The radio fetches
only over https on port 443, from the library address (changeable under *Library address*; ours sits
beside the scene packs, `AUDIO_LIBRARY_URL` in `include/config.h`). To make your own library, render
clips with `tools/gen_announcements.py` (Kokoro) or `tools/gen_elevenlabs.py` (ElevenLabs: stock voices,
or new ones designed from a description), then `tools/audio_packs.py build` and
`tools/audio_packs.py upload --to s3://<bucket>/audio` (S3 or R2, with your own AWS CLI profile; its header
says how), or put the built folder on any https site. Each version of a pack gets its own folder, so
clips can be cached for good and a radio never gets a new catalog with an old clip; the catalog goes up
last. Both generators give the clips the same polish: rumble and hiss cut, gentle compression, then
each clip brought to the same loudness (−17 LUFS) by one measured gain, with a limiter for the peaks.
ElevenLabs voices made on its free plan are for non-commercial use and must credit it, so their names
carry "elevenlabs.io"; a paid plan lifts both.

The card is driven directly (`src/sdcard.cpp`) with the SdFat library on top: the framework's own SD
support is built without exFAT. The slot's power is switched by GPIO 45 (low = on); the card's I/O
voltage comes from the chip's LDO channel 4.

**Flash layout** (`partitions_32mb.csv`): two 6.25 MB app slots (for updates), 6 MB for the web files
and your settings files, 13.4 MB for downloads. The layout changes only with a USB flash (`pio run -t
upload`): a radio that has only had over-the-air updates keeps its old one, and web-file updates for
the new layout won't fit it (it says so). The web files' partition starts where it always did, so
your stations and accounts there stay, and it grows to its new size the next time it starts.

## Speakers, subwoofer and room system

Sound tab:
- **Balance** (`setChannelBalance`) and **output**: stereo, mono, left only or right only (`setChannelMode`).
- **Subwoofer setup** (`setSubLPF`): crossover 30–250 Hz, phase 0/180°, delay, and whether the main
  speakers also get the bass. The Bass slider/knob is the sub level in dB; the Subwoofer button turns
  the sub output and the speaker relay off.
- **Room audio system**: the WiiM Amp Pro has no line or optical out, so a 5.1/7.1 receiver connects
  through its **USB audio out** and a USB-to-optical adapter or USB DAC. "Room system" switches the
  WiiM's output to USB (`setAudioOutputHardwareMode:8`; the speaker mode is read first and restored
  when switching back). "Fixed volume" holds the WiiM at full level so the receiver sets loudness.
  The receiver's surround mode spreads the stereo to all its speakers.
- **Synced speakers**: finds WiiM/LinkPlay players on the network (mDNS `_linkplay._tcp`) and
  groups them with Shantyman (`ConnectMasterAp:JoinGroupMaster` / `multiroom:SlaveKickout`).

These commands aren't in WiiM's published API (they come from the community's reverse-engineered
lists) and are confirmed on other WiiM models: check them on the Amp Pro during the bench check.

## Status

Done: configurable controls, spoken mode announcements, WiFi setup portal, sleep timer, wake-to-radio alarm, hardware test screen, stream fallback + weekly check, firmware updates from GitHub releases, backup/restore, internet-outage handling, tuning fades, dial calibration UI, EiBi import + daily auto-update, state + persistence, front-panel mapping, streamed radio with snap and static,
SW time windows, WiiM volume/mute/source/play/presets, status following (external volume,
Bluetooth auto-switch), power + sub relay sequencing, turntable-aware power-off, dial
homing/positioning, dial lights, web app with live sync and station editor, OTA.

Waiting on the bench check: WiiM treble/bass/sub commands (stubs log for now), Bluetooth
pairing command, `mode` numbers, `status` strings used by the stream fallback, USB-present detection for Phono-hold. Also needed on the
bench: INA219 threshold and LED zone counts.

### Internet stations

The **Internet** tab under Stations holds streams with no spot on the dial: Radio Browser
streams and WiiM presets (the way to get SiriusXM, Pandora and other signed-in services in).
**Pick from WiiM presets** lists what's saved on the WiiM and adds it in one tap. Play them
from the **Internet** source button; the tuning knob, the station keys and ◀ ▶ step through
the list in the order you set, and a front-panel key can be mapped to "Internet stations".

### Finding the amp

The radio finds the WiiM by itself, so a DHCP address change doesn't matter. It remembers the
amp's uuid on first contact and looks in this order: the saved address (an IP or a DNS host
name), mDNS (`_linkplay._tcp`), then a quick search of its own subnet plus any subnets listed
under Setup → Settings → Amp → "Address and other networks" (port 443 probe, then
`getStatusEx`). mDNS only crosses VLANs if the router repeats it; the subnet search works
across routed VLANs as long as the firewall lets the radio reach the amp on TCP 443. This
runs at boot and whenever the amp stops answering for 15 s. A DHCP reservation still makes
it instant.

### Favorites

Favorites are frequencies, up to 8 per band. Save one with ☆ Favorite on the Radio page or
by holding a band button. The Radio page lists the current band's favorites (with the station
name) to tap and tune or ✕ to remove; on the cabinet, tapping a band's button while on that
band steps through them. The button and list only show for AM/SW/FM, since Internet stations
have their own list.

### Tuning from the app

The Radio page tunes like the dial: drag the slider (its scale shows the band, with a dot for
each saved station), tap ‹ › for one step (10 kHz AM, 5 kHz SW, 0.1 MHz FM; hold to keep
going), or tap the frequency and type one. ◀ ▶ Station jump between stations.

### Local stations (any frequency)

Tune anywhere on AM or FM and the radio plays the local station on that frequency. It needs
to know where it is (Stations → Local stations → Location), three ways:

- **Automatic (the default):** on first start the radio estimates its area from its internet
  connection (ipapi.co, falling back to freeipapi.com; both free, HTTPS, no key) — good to
  roughly the city, plenty for this search — and re-checks weekly while it's off. A move of more
  than 30 km redoes the search. A VPN on the router throws it off; fix the location then.
- **Use my location:** the app asks the phone's browser for its position once (browsers only do
  this over HTTPS) and fixes it there. The place name comes from OpenStreetMap's Nominatim,
  looked up once per change and credited in the app.
- **Fixed by hand:** a ZIP code (geocoded by Zippopotam.us) or coordinates such as
  `41.88, -87.63`. A fixed location never changes by itself; *Automatic* goes back.

A ZIP code set before automatic location existed is kept as a fixed location. The location is
in backups; changing it is an admin setting. The radio also works out which country it's in
(from the internet location, or the OpenStreetMap place lookup for a fixed or phone location).

- **Range:** 120 km for FM by default (AM a quarter further), set in Stations → Local stations
  (50–300 km; members and admins). Changing it looks everything up again.
- **Where the data comes from:** a weekly job on GitHub (`.github/workflows/stations.yml`,
  `tools/stations/build.py`) gathers every source below, merges them (names, streams, types) and
  publishes the result on this repository's `station-data` branch as 2° × 2° map tiles. That
  branch is replaced by one fresh commit each week, so old versions never pile up. The radio
  downloads only the tiles that reach within its range of the place (usually 2–4 files of a few
  KB, so well under a second; stations across a border come along too), uses each only if its
  size and SHA-256 match the block index (a cut-off or garbled tile is discarded and the lookup
  retried later), and keeps what's in range. In the US, if the tiles can't be had, it asks the
  FCC live instead. Sources:

  | Country | Source | Licence |
  |---|---|---|
  | United States | FCC AM Query / FM Query, whole country (the live FCC search is the fallback) | Public domain |
  | Canada | ISED Broadcasting database (`baserad.zip`) | Open Government Licence – Canada |
  | Brazil | Ministério das Comunicações, radiodifusão open data | Dados abertos |
  | United Kingdom | Ofcom transmitter parameters (when Ofcom lets the build download it) | OGL v3 |
  | Australia | ACMA broadcast transmitter data (when reachable) | CC BY |
  | Everywhere else | Wikidata radio stations with a frequency and a location | CC0, community |

  Wikidata is searched for every kind of radio station (any subtype) with a frequency, and also
  fills in names where an official list has only call signs or licensee companies. Each station
  is then matched to its stream on Radio Browser (call sign, name, frequency and place); a
  matched stream's id is stored with it, and where two stations share a frequency the one with
  a known stream plays first.
  Wikidata coverage is uneven (good in some countries, a handful of stations in others, often
  located by city rather than transmitter); `index.json` on that branch has the count per country.
  Where there's no list, the app says so and your own stations still work.
- Stations without a matched stream are searched for by name (by call sign in the US).
- **Station types:** each station gets types (news, talk, sports, public, college, religious,
  country, rock, pop, hip-hop, jazz, classical, oldies, dance, latin, kids, community) from its
  stream's Radio Browser tags and its name. Stations → Local stations has a chip for each type
  on the band (with counts) and *Online only*; a frequency shows when any of its stations fits.
- **Stream indicator:** every station list in the app shows a dot — green on the air, red not
  working, hollow not checked yet. The radio checks the local stations' streams itself after each
  search (and when you switch back to a place), all streams weekly while it's off, and whenever
  one plays; results for recently picked places are kept a month.

The result is kept in `/local.json` and refreshed monthly.

**Place bar (the display).** Centred between the now-playing info and the visualizer, a compact bar shows the place whose
local stations are playing, with its weather icon, temperature and local time (Open-Meteo, no
key, refreshed every 30 minutes on the radio). Tapping it opens the place picker: the radio's own
location, your favourites (☆ to save, ★ marks your default), a city search and *Use this
device's location*. Members and admins pick a place (guests and limited profiles just see it); it changes which local stations
are offered for everyone listening, while the radio's own location, time zone and schedules stay
the admin's settings. The bar ends with the search range. When a place is picked, the radio's own weather shows under the clock,
and the clock keeps the radio's time. Favourites and the default are saved with each profile's
display settings (guests: in that browser); a profile's default is picked when it starts using a
screen. Searches are cached per place (the 8 most recent, up to a month each), and each saved
favourite is looked up in the background as soon as it's saved (and refreshed before its month
is up), so picking a favourite is instant even the first time. °F or °C: Display settings → Screen (automatic is °F in the US). The full-screen visualizer and the screensaver always show
the radio's own local time (with its time-zone abbreviation), weather and place in a corner, on
three lines, drifting a little against burn-in; the place bar's time carries its zone too.

Order on each frequency:
1. A station in your own list always plays.
2. Otherwise the local station with the best power ÷ distance² score (full-time AM before
   daytime-only; boosters and unbuilt permits are skipped).
3. Otherwise static.

Same frequency, different towns: the others are shown on the Radio page as "Also on this
frequency". Picking one adds it to your stations, so from then on it plays there. Streams are
found by call sign on Radio Browser; if the wrong one comes up, use Find stream on that
station. VERIFY on the bench: the FCC query parameters and output layout (the parser finds
fields by content, so small layout changes are tolerated). Outside the Americas AM channels are
9 kHz apart; each still locks from the nearest 10 kHz dial step. FM stations below 88 MHz
(87.5–87.9 in Europe, Japan's 76–90 MHz band) are off this dial and left out.

### Opening the WiiM Home app

While the amp is answering, "Open WiiM Home" buttons appear in Setup → Settings (Amp), on the
Radio page in Internet mode, and next to the preset picker. On Android they open the app
directly (package `com.linkplay.wiimhome`, Google Play if it isn't installed). WiiM publishes
no app link for iPhone, so there it opens the App Store page, whose Open button launches the
app. On a computer it opens WiiM's download page.

### Control layouts

Setup → Controls offers two starting layouts (loaded into the editor; Save applies them):
- **Modern (default):** Power, AM, SW, FM, Phono, Bluetooth; volume, treble, bass, tuning.
- **Original 1946:** the 46-1209 as Philco built it. Key 1 (leftmost) Radio ⇄ Phono (hold: Bluetooth);
  keys 2–6 station presets: tune a station, then hold a key 1.5 s to store it there (the dial
  flashes). Knobs, as labelled on the set: upper left OFF-ON-TONE (turn: treble; two clicks past
  the minimum switch off and the first click up switches on, like the original switch; push: power),
  lower left VOLUME, upper right PB / BC / SW band selector (one band per click,
  AM → SW → FM; push: Internet stations), lower right DIAL TUNING.

### Haptic knobs (Stage 1.5 option)

Each knob can be an iFlight GM4108H-120T gimbal motor (hollow shaft, 24N22P = 11 pole pairs,
47 mm across) with an MT6701 angle sensor, a SimpleFOC Mini driver
and an ESP32-C3 SuperMini (`src/knob/`, built with `pio run -e knob`, same image on all
four). The controllers sit on the main I2C bus at 0x30–0x33, set by two strap pins
(GPIO20/21 to GND for bits 0/1: upper-left 0, lower-left 1, upper-right 2, lower-right 3).

- Feel comes from each knob's job in the control map (`lib/core/knob_map.*`): volume
  51 clicks over 300°, tone/bass 21 clicks (plus an off notch with turn-to-off), band 3 firm
  detents, tuning one click per step with stops at the band ends. Per-knob Feel: free,
  light, medium, firm.
- The arrow follows the value: change the volume in the app and the knob turns to match
  (never while someone is turning it). Calibrate once per knob with Setup → Controls →
  "Set arrow" (turn it to its lowest mark first).
- Haptics stay on in standby. Unplugged, the knobs spin freely and re-sync at power-up.
- A knob with no controller falls back to its EC11 encoder.
- Pins on the C3: PWM 0/1/3, driver enable 10, MT6701 SSI CLK 6 / DO 5 / CS 7, I2C SDA 8 /
  SCL 9, push switch 4. `TORQUE_V` in `src/knob/main.cpp` sets how firm the stops are.
  VERIFY on the bench: pole pairs, sensor SPI mode, GPIO8 with the
  bus pull-ups.

### Phono drawer light

Like the original's lamp switched by the phono compartment door: the last 8 LEDs of the
SK6812 strip go in the drawer, chained after the 40 dial LEDs (data out of the last dial
LED, then a 3-wire lead with slack at the hinge). Opening the drawer fades it up, closing
fades it down; with the radio off it goes out after 10 minutes. On/off and brightness in
Setup → Settings.

### Back-wall glow

Leftover strip on the back of the cabinet, facing the wall, so the wall behind the radio glows
around it. It is chained after the drawer (data out of the last drawer LED). Mount it in an
aluminum channel with a diffuser on a strip of wood, not on the original back, and keep it clear
of the open back where the amp and sub breathe. For more than about 40 LEDs, add a second 5 V
feed at the far end, straight from the 5 V converter. It has its own color, effect and
brightness, and fades in with the radio (or stays on with it off, if it's on in the off look; see below).
It's **off in the Classic scene** and on in Warm glow, Night (very dim), Fireside (flicker),
Party (color cycle) and Rainbow. By voice it's "Shantyman back light", offered once its LED count
is set. Setup → Settings → Back-wall glow.

It can be up to three pieces — **left side, top, right side** — each its own zone with its own
count and Reversed box, so each piece can run whichever way it was easiest to mount. Pick which
side the wire from the drawer reaches first. Left and right are as you face the front of the
radio; they still act as one light, and effects climb the left side, cross the top and come down
the right side. Leave a side at 0 if it isn't fitted (this build starts with the top only).

### Floor glow (not fitted yet)

A strip under the cabinet's base, facing the floor, last on the chain (after the back wall). It
works like the back-wall glow — its own on/off, color, effect, brightness and "also with the radio
off" (a night light), off in Classic and on in the other scenes (a little dimmer than the back
wall), and "Shantyman floor light" by voice — but stays hidden until its count is set in LED layout.
The back-wall and floor glows share one implementation (`src/ambient.h`).

LED counts are set in the app (Setup → Settings → LED layout): shortwave scale, broadcast
scale, drawer, the back wall's left side, top and right side, and the floor glow, in that order
along the strip (or right side, top, left side if the back wall is wired from the right), up to
300 in all.
`lib/core/led_layout.*` maps them onto the strip and is unit-tested. Count them with Hardware
test → LEDs → one by one, which should run left to right across each part. Any part can be
marked Reversed, for a strip that runs right to left — handy for a serpentine run from the
end of one scale back along the next, so no jumper wire is needed. `include/config.h` only
holds the defaults (20 / 20 / 8, back wall 0 / 0 / 0, floor 0, none reversed; 0 means not fitted).

**The strip on this build:** one SK6812 RGBW strip, 1 m at 144 LEDs/m (144 LEDs). Set LED layout
to about **29 / 29 / 8**, back wall **0 / 78 / 0** (each dial scale ~20 cm, the drawer 8, the
remaining ~54 cm along the top of the back), then confirm with *one by one*. Adding sides later
only means filling in their counts. At full white all 144 could draw ~8–11 A; the
3.5 A budget below covers it.

The strip is kept within a power budget (`LED_BUDGET_MA` in `include/config.h`, 3500 mA by
default, sized for the 12 A 5 V rail): a frame that would draw more — rainbows or white with
every channel at full, say — is dimmed evenly instead of overloading the supply or the strip's
thin copper.

Light colors are set per mode in Setup → Settings → Light colors: FM, broadcast, shortwave,
phono, Bluetooth, other sources and radio off, each with a dial color and a cabinet (drawer)
light color. Each color is RGB plus the strip's warm-white channel. They take effect
immediately, are saved and go in backups; Reset all colors restores the defaults (warm white,
FM a little amber, other sources a dim glow). Warnings blink only the two ends of each scale, over your colors: blue while Bluetooth
is pairing, red (slower) while the network or the WiiM can't be reached. Radio off is a mode like the others: its dial
color is black by default, so the dial goes dark, but any color keeps it glowing in standby.

**Two looks: radio on and radio off.** The lights keep one look for while the radio is on and one
for while it's off (in standby: no sound). Each covers the dial's colors, effects and brightness, the
drawer light, and every light zone's on/off, color, effect and brightness. The app, voice and scenes
change the look that's showing: with the radio off, "Alexa, turn on Shantyman shelf light" or
setting a zone in the app lights it with no sound, and that becomes the off look; the on look comes
back each time the radio turns on, unless a mood brings its own (a mood that turns the radio on sets
the on look; the **Nightlight** mood, lights only, sets the off look). Setup → Lights says which look
you're changing. Builds before this kept one look, with zones optionally *Also with the radio off*:
on first start those zones are lit in the off look and the rest are off in it.

Each mode also has a **dial effect** with strength and speed sliders (the cabinet light stays steady):
steady, breathe, old bulb flicker, color drift (needs a color, not just warm white), scrolling
rainbow, color cycle, wave, scanner, marquee chase and twinkle, and five music effects —
loudness, beat pulse, VU meter, spectrum (low notes left, high right) and a rainbow that steps
on each beat. Timed effects also have a speed slider. For the rainbows, strength blends from
the mode's color to full color. Moving effects run left to right, so a scale that runs
backwards needs Reversed ticked in LED layout. With
FM, where both scales light, each scale runs the effect on its own.

Music effects need the ESP32 to hear the audio, which the WiiM doesn't report, so a PCM1808
ADC board (I2S: MCLK GPIO1, BCK 2, LRCK 21, OUT 38; straps FMT, MD0, MD1 to GND) reads line
level. Its left input takes the WiiM's sub out, split off the Fosi feed with an RCA Y — bass
for the beat and loudness. Its right input is optional: full range from a speaker-level to
line-level converter on the speaker outputs, which makes the spectrum span the whole range
(without it, the spectrum only shows what's in the sub signal). Automatic gain keeps the
effects lively at any volume.

The tap only hears what the radio's own amp plays. When sound goes elsewhere (USB output to a
receiver), the sound is paused, or no board is fitted, music effects breathe gently instead,
and the app's Light colors section says why next to a live level meter.

## Ethernet

Plug a network cable into the board's RJ45 port and the radio uses it instead of Wi-Fi: Wi-Fi steps
aside so the radio isn't on the network twice, and comes back by itself if the cable is unplugged.
Nothing to set up. Diagnostics and the hardware test say which one it's on. (Expect a new address from
the router the first time, since Ethernet has its own MAC address; the radio's own name follows it.)

The board's BOOT button shares a pin with Ethernet. With a saved Wi-Fi network, the port starts two
minutes after power-on, once the BOOT recovery window has closed (Wi-Fi covers those two minutes). A
radio with no Wi-Fi saved starts Ethernet at once; recovery then uses the Volume and Tuning knobs held
together. VERIFY on the bench: plug in a cable and look for `ethernet: up` in the log.

**The PoE board** (Waveshare ESP32-P4-WIFI6-POE-ETH) has the same on-board wiring as the DEV-KIT
(the same Ethernet chip and pins, codec, SD card and Wi-Fi chip), so it takes the same firmware and
pin map. With Waveshare's plug-in PoE module fitted, a PoE switch powers the controller through the
network cable. It has 32 MB of flash, and the default build uses all of it (see *SD card and downloads*);
the DEV-KIT has 16 MB and its own build, `-e shantyman-16mb`.

## Networks and VLANs

A typical split: the radio (the ESP32 controller) and the WiiM on a **devices** VLAN, phones and
laptops on the **main** network, visitors on an isolated **guest** network.

- **Give the radio and the WiiM fixed addresses** (DHCP reservations).
- **Main → radio**: allow TCP 443 to the radio's IP — the only port it opens (app, display,
  library, WebSocket, and laptop firmware uploads).
- **Guest → radio**: TCP 443 only (see Guests below).
- **Radio ↔ WiiM**: same VLAN, nothing to do. If the WiiM sits elsewhere, set its address in the
  app (Setup → amp address) or add its subnet to *Other subnets to search*.
- **Media server (Plex etc.) on another VLAN**: discovery (SSDP multicast) doesn't cross VLANs, so
  add the server **by address** in the library's server list (owner only): an IP, `host:port`, or
  the full description URL. The radio asks it directly and tries the usual places (Plex :32469,
  MiniDLNA :8200, Synology :50001, Emby :8096…). Allow **radio → server** (the DLNA port, e.g.
  TCP 32469 for Plex) and **WiiM → server** (Plex's DLNA streams come from that same port), since
  the WiiM fetches the music itself.
- **Names**: `shantyman.local` (mDNS) only works on the radio's own VLAN unless your router repeats mDNS
  between networks (UniFi "mDNS", OPNsense/pfSense Avahi, OpenWrt umdns/avahi reflector). The
  dependable alternative is a **local DNS record** in your router (e.g. `music.home.arpa` or
  `music.lan` → the radio's IP), which works from every VLAN whose clients use the router's DNS.
  The QR codes use the IP, so they work regardless.
- **WiiM Home app** from the main network also needs mDNS repeated (it finds the amp that way).
- The radio itself needs the internet (time, station streams lookup, updates).

## Accounts, profiles and HTTPS

**Risky admin actions ask for the password again**, even when signed in: restoring a backup,
Wi-Fi setup and forgetting the Wi-Fi, installing firmware, accounts (adding, removing, roles,
someone else's password), guest links, voice control setup, your own visualizer code, the
certificate and Home Assistant settings. Once confirmed, that screen isn't asked again for 10
minutes. Upload and renewal scripts with their own tokens aren't affected.

Nothing is public: the app and the display need a sign-in, and guests need the passcode in the QR.
Everything is served over HTTPS on **port 443 only**; port 80 is closed. The radio's internal
web server listens on its own loopback address, behind the HTTPS front end, and the WiiM fetches
the static clip, announcements and library playlists over HTTPS too. The one exception is the
first-time setup Wi-Fi (*Shantyman-Setup*): its page is plain http on that network's own address,
only while it is up, because phones only pop up a setup page that way.
**Bench check:** confirm the WiiM accepts the radio's certificate (static between stations,
spoken announcements, playing an album from the library). If it won't take the self-signed one,
a real certificate for your own domain fixes it.

- **First run**: the first visit asks for a name and password; that account is the admin.
- **Admins** change settings, stations, accounts, guest access, the network name and firmware.
  **Members** use the radio (sources, stations, volume, library, their own favorites). Add
  people in the app's **Setup → People → Accounts**; you can also reset passwords and change roles
  there. The last admin can't be removed.
- **Profiles** work like Netflix: an account signs in once on a device and owns several profiles
  (up to 8), e.g. you and the kids. Each time the page opens it asks **Who's listening?**; tap a
  profile to go in, and tap the name chip at the top later to switch. On start-up a screen nobody
  touches carries on as its last profile after 10 s, so a wall display comes back by itself after
  a power cut. A profile can have a **PIN** (4–8 digits, set in *Manage profiles*): it's asked when
  a screen picks that profile for the first time and when someone links Alexa or Google to it;
  five wrong tries lock it for five minutes, and admins can reset it. A PIN profile never carries
  on by itself. One profile per screen: to listen together, share moods and looks with everyone.
  A profile's display settings (theme, clock, visualizers, screensaver) follow it to any screen.
  *Manage profiles* adds, renames, recolours and removes them.
- **Profile types.** Each profile is an *Admin*, *Member* or *Limited* one, never more than its
  account (*Manage profiles* → *Profile type*). A screen or voice link acts as its profile's type. A
  Limited profile (e.g. for kids) plays anything (any source, station or track), picks moods, light
  looks and sound profiles, sets the sleep timer and turns the volume up to its limit (*Loudest it can
  go*). It keeps its own choices too: favourites (the ☆ on the dial), display settings, default look
  and sound, its own private moods and its own versions of the radio's moods. What it can't do is
  fine-tune (tone, light colours, effects, brightness), change the radio's stations, place or setup,
  share anything, or make guest codes and account changes; the app hides those for it. Give the
  other profiles a PIN so a limited screen can't just switch to them.
- **Your own versions.** Changing one of the radio's moods (Christmas, Party…), light looks or
  sound profiles changes it just for your profile; everyone else keeps the radio's. Only the
  settings you changed are kept, and each has its own *Reset* (or *Reset all*) to go back to the
  radio's, no admin needed. Your default look and sound are yours too (*Use the radio's* goes
  back). Admins also get *For everyone* to change the radio's own version. The radio's knobs and
  Home Assistant use the radio's versions; voice uses the linked profile's.
- **Signed-in devices** (Setup → People): each device's browser and when it was last used; sign
  one out (a lost phone) or *Sign out everywhere else*. Admins see everyone's.
- **Forgot the admin password?** Switch the radio on, then within 2 minutes **press in the Volume
  and Tuning knobs together and hold them for 10 seconds** (the board's **BOOT** button held for
  10 s does the same, but not while switching on — that starts the chip's download mode). This
  pair is fixed, whatever the app's control map says, so a remap can't lock you out. For
  15 minutes the sign-in page offers *Recovery*: an admin's name and a new password (or a new name
  for a new admin). It needs someone at the radio, so nobody can do it over the network.
- Sign-ins last 60 days per device (*Sign out* in the profile sheet ends it). Five wrong passwords
  pause sign-in for 30 s. Passwords are stored salted and hashed (PBKDF2-SHA256).
- **Other sites can't use your sign-in.** Requests that change something must come from the
  radio's own page (the Origin check), and the API refuses anything the browser marks as coming
  from another site or as a page navigation, so a link elsewhere to, say,
  `/api/lib/addserver?addr=…` does nothing even while you're signed in. Home Assistant settings
  and dismissing notifications are admin-only, like the pages they're on.
- **Music library and voice control.** A media server can only send the radio back to itself:
  its browse address must be on the same host as its description, never the radio's own
  address, and answers are size-capped, so another device answering discovery can't make the
  radio fetch or post elsewhere or run out of memory. The play queue link the WiiM fetches
  carries a random code that changes with every queue. Alexa/Google account linking only sends
  codes to Amazon's and Google's exact linking pages.
- **Certificate**: out of the box the radio makes its own (self-signed, for `shantyman.local`, the
  short name and its IP). Browsers warn once per device until you trust it.
- **Automatic certificate (Let's Encrypt)** — no warnings, renewed by the radio itself about 30
  days before expiry (Setup → People → HTTPS certificate → *Automatic certificate*):
  1. Pick a name on your domain, e.g. `music.yourdomain.com`, and point it at the radio's fixed IP:
     an A record in Cloudflare set to *DNS only* (not proxied), or your router's local DNS (some
     routers block public answers that point to a local address).
  2. Choose how the radio proves it owns the name. It's a DNS check, so nothing on the internet
     connects to the radio:
     - **Cloudflare API token**: My Profile → API Tokens → *Edit zone DNS*, Zone Resources: only
       your domain, Client IP Address Filtering: your home's public IP. The token can edit that
       zone's DNS (Cloudflare can't limit it to one record). To keep it out of your main zone,
       add a CNAME `_acme-challenge.music.yourdomain.com` → `_acme-challenge.music.<second domain>`,
       scope the token to the second domain, and enter that name under *Keep the token out of your
       main domain*.
     - **acme-dns**: tap *Register* (the public `auth.acme-dns.io`, or your own server), then add
       the CNAME it shows: `_acme-challenge.music.yourdomain.com` → `<id>.auth.acme-dns.io`. The
       radio's acme-dns login can change only that one record. Whoever runs the acme-dns server
       could also get a certificate for that name.
  3. *Check setup*, then *Save and get certificate*. It takes about a minute; the HTTPS server
     restarts with the new certificate. *Test mode* uses Let's Encrypt's staging server (not
     trusted by browsers, no rate limits) while you try it out.

  The DNS records are set once and never change; only the radio's check value changes, and the
  radio writes and removes it itself. If a renewal fails it keeps the current certificate, says
  why in the app, and tries again after 1 h, 4 h, then daily.
- **Your own certificate**: paste a chain and key, or push renewals from another machine with a
  token (*Push token…*, shown once):
  ```
  curl -X PUT https://music.yourdomain.com/api/tls \
       -H "Authorization: Bearer $SHANTYMAN_TLS_TOKEN" -H "Content-Type: application/json" \
       -d "$(jq -n --rawfile cert fullchain.pem --rawfile key privkey.pem '{cert:$cert,key:$key}')"
  ```
  *Back to self-signed* undoes either.

## Diagnostics and alerts

Admins get **Setup → Diagnostics**: version, uptime and why the radio last restarted (power on,
crash, watchdog, brownout…), free memory, Wi-Fi signal, and the last 300 log lines (*Copy* to paste
them into a bug report) — useful once the USB port is out of reach inside the cabinet.

Things that need an admin's attention show as a **⚠** chip on the display and a banner at the top
of the app: a failed update, a version that was rolled back, or an HTTPS certificate that is close
to expiring or failing to renew.

## Lighting scenes

**Light zones**: besides the dial and the drawer light, up to 8 of your own lights, each named
(Back wall, Shelf, Under the bar): LED strips that continue the same chain after the drawer (LED
count, order along the strip, reversed or not), strips on a data pin of their own (RGBW such as
SK6812, or 3-color such as WS2812B; zones given the same pin chain in list order; up to 5 extra
pins), or plain dimmable lamps on a controller pin (PWM). The app refuses pins the board or your
controls already use, and one power limit covers every strip together (`LED_BUDGET_MA`), 300 LEDs
in all. Use a level shifter (e.g. 74AHCT125) on each extra data line, as on the main one.
Each zone has its own on/off, brightness, colour and effect (music effects too), in the on look
and the off look (below), and is part of every lighting scene. Builds that had the fixed back-wall
and floor glows keep them as two zones. Alexa and Google offer every fitted zone as its own light,
by its name ("Shelf" becomes "Shantyman shelf light").

Setup → Settings → **Lighting scenes**: one tap sets every light — dial brightness, the drawer
light, your light zones, and the color and effect for every mode. Built in: Classic, Warm glow, Night, Fireside,
Party, Rainbow, Velvet, Cinema (dim warm amber dial, a soft back-wall wash). Set the lights up the way you like and *Save the current look as…* a new scene
(or over an old one), remove scenes, or bring the built-in ones back. Changing any light by hand
leaves the scene. Scenes are in backups and work by voice ("Alexa, turn on Shantyman Night").

## What's connected

Not every build has every part, so the app, the display and Alexa and Google only offer what's there
(Setup → Settings → **What's Connected**):

- **Turntable** and **Subwoofer** can't be detected, so they're switches (both on by default). With the
  turntable off, Phono is hidden everywhere: app, display, voice, and the Phono key and drawer do nothing.
  With the sub off, its controls are hidden, the sub output and relay stay off, and the main speakers get
  the full range.
- **USB drive** and **media servers** are found automatically. The radio listens for media servers
  announcing themselves on the network, so a NAS or Plex coming online shows up straight away, and the
  WiiM's own server for a scanned USB drive (WiiM app → USB Disk Detected → Scan Now, once per drive)
  says when the drive goes in or out. Announcements can get lost, so it also checks every 10 minutes
  while the radio is on, just after it's switched on, and at start-up (VERIFY on the bench that the
  WiiM announces and withdraws its USB server). While one is
  missing its button is greyed; tapping it looks again (USB then plays if a drive is there now), and
  "Check now" does the same. Asking Alexa or Google for USB by name works the same way; stepping through
  inputs skips the missing ones.
- **TV** appears once its input is set (below).

## TV and other inputs

Not every build has one, but the software supports a TV or other outside audio source wired into the
WiiM: Setup → Settings → **TV and other inputs** picks which input it is on (optical, HDMI ARC,
co-axial or the second line in; none by default). Once set, a **TV** source appears in the app, on the
display and in Alexa and Google ("Alexa, change the input on Shantyman to TV"); the announcement says
"T.V.". Without an input set, TV stays hidden and moods that use it leave the music alone. The WiiM
`switchmode` names (`optical`, `HDMI`, `co-axial`, `line-in2`) still need a bench check.

## Moods

**Moods** set up the whole radio in one go: a lighting scene, something to play, and optionally
the sound profile, volume and a sleep timer. Built in: **Classic** (the radio as it was: Classic
lights, Vintage sound, back to the dial), **Party** (Rainbow lights, dance music,
volume 60), **Dinner** (Warm glow, jazz, 30), **Bedtime** (Night, ambient, 18, 30-minute sleep
timer), **Nightlight** (lights only: the dial and glows low and warm, no sound; the radio turns
off and keeps this as its off look) and **Romantic** (Velvet: low deep red and magenta breathing slowly, R&B, 28, an hour's
sleep timer) and **Movie** (Cinema lights, the TV input, Voice sound, 40; only on radios with a TV input set). Music can be a **genre** (the most-listened working stations with that tag in
Radio Browser; ⏭ picks another one), one of your internet stations, a dial station, the dial's
last band, whatever's playing, or **nothing** (lights only: the radio turns off and the mood's
scene becomes its off look). Members and admins make and edit moods (Setup → Lights → Moods); **anyone can turn one
on**, guests too, from the display's ✦ button or by voice ("Alexa, turn on Shantyman Party").
A guest's mood volume stays within the guest limit.

**Saying a mood:** "Alexa, turn on Shantyman Party", "Hey Google, activate Shantyman Party" (the radio's voice name, then the mood), or any phrase you like through an Alexa or Google Home routine. If one Alexa or Google account links two radios with the same name, the second is "Shantyman 2" (then 3…), in the order they were linked; the radio's Voice settings show it next to that link. Renaming a radio and saying "Alexa, discover devices" clears it.

**Holiday moods** (each with its own lighting scene): **Christmas** (red dial twinkling over green,
Christmas music), **Hanukkah** (calm blue and white, Jewish music), **New Year's Eve** (gold and white
sparkle, party music, volume 60), **Valentine's Day** (pink and deep red breathing, love songs),
**St. Patrick's Day** (green waves, Irish music), **Fourth of July** (red chasing over blue with white
bursts, Americana), **Halloween** (flickering orange and purple, Halloween music) and **Thanksgiving**
(warm amber, a low firelight glow, acoustic). In their season (e.g. Christmas from Nov 25 to Dec 26,
Hanukkah from Nov 20 to Jan 5, since it moves with the Hebrew calendar) they're first in the list
and on the display's ✦ sheet; the rest of the year they're under *More holidays* in the app, and always
by voice ("Alexa, turn on Shantyman Christmas"). Radios set up before they existed get them once;
one an admin deletes stays deleted. VERIFY: each genre tag finds good stations in Radio Browser.

**Mood visuals.** Each mood also picks the now-playing display's full-screen visual: a Christmas tree
with twinkling lights and snow, a menorah, fireworks (red, white and blue for the Fourth), hearts,
shamrocks, jack-o'-lanterns with bats, falling autumn leaves, a fireplace for Dinner, a lava lamp for
Romantic, the VU meters for Classic (Bedtime leaves it alone). While the mood plays, the visual stays
on that effect (no cycling), the screensaver and the ⛶ button start with it, and a display nobody has
touched for a minute switches to it straight away. Your own moods can pick any visual in the editor.
Holiday moods are in the display's ✦ moods sheet, marked *Holiday*. Display settings → *Mood visuals*
turns the full-screen visuals off for that screen.

While a holiday mood plays, the display also takes its colours (the accent and glow; the background and
text stay your theme's) and shows a faint pattern of its own behind everything: snowflakes, hearts,
shamrocks and so on. Display settings → *Holiday colours* and *Holiday backgrounds* turn each off for
that screen; the dim Night theme never changes.

**Default look and sound:** tap the highlighted light look or sound profile to go back to the default
(Classic and the first profile to start). Pick your own in the radio app: *Change a scene…* → a look →
*Make default*, or *Make default* next to the sound profile.

**Ending a mood:** tap the highlighted mood again (it says *Tap to end*), in the app or on the display. That
puts the lights back to how they were before it started. The music, volume, profile and sleep timer
stay as they are. Turning the radio on or off also ends the mood, so the next time it turns on it shows
its usual on look. In Home Assistant, choosing *None* in the Mood select does the same.

The holiday visuals follow the music: the fireplace's flames are a spectrum (bass in the middle,
louder = taller and hotter, a beat flares it with sparks), the tree's lights light up by band from
bottom (bass) to top (treble) with a sparkle wave up the tree on each beat, and the menorah's eight
flames are the eight bands (the shamash follows the overall level). The menorah lights the right
candles for the night of Hanukkah (first at nightfall on the eve), only the shamash in the weeks
before, all eight after.

There are two fireplaces: the everyday one (Dinner) and a Christmas one with knitted stockings and a
lit garland whose bulbs follow the music. The fireplaces, tree and menorah can also sit on a real
photo or looping video (a *plate*) with the live light drawn over it, a slow camera drift and a film
look; with no plate they use the painted scenes. Plates are looked for beside the display page first
(a display app can bundle them on the tablet), then on the radio. See
[docs/photo-plates.md](docs/photo-plates.md) for the format, licensing and a shortlist.

**Scenes** (Scapes) are scenic video for the full screen (coastlines, mountains, water, forest, desert,
Earth from space, real fireplaces), public-domain footage made into seamless 1080p/4K loops that
cross-fade on track changes and warm with the music. They're hosted as packs on a website; each
display downloads the packs it wants into browser storage (Settings › Scenes), so they play offline
and use none of the radio's flash. The display also installs as an app (it has a service worker and its
own manifest) when opened on the radio's secure address. Build and publish the packs from a computer
with [tools/scapes](tools/scapes/README.md); hosting is `cloud/scapes-deploy.sh` (S3 + CloudFront) or
any static host with CORS.

**Hidden surprises**, every few minutes at random: Santa's sleigh across the moon in the window by
the tree, a log settling with a burst of sparks (and in December, Santa's boots coming down the
chimney), a dreidel spinning across the table and falling, a witch crossing the Halloween moon or a
ghost drifting by, the new year bursting in gold around New Year, a star-shaped firework on the
Fourth, a big beating heart, a rainbow with a pot of gold, a turkey strutting through the leaves.
Add `?eggs` to the display's address to see them every few seconds.

**Whose scenes and moods.** Every chip says under its name: *Built-in*, *Everyone's* (made on this radio), *Yours · private*, *Yours · shared*, or *Shared by Kids* (the owner's profile name, plus their account if it isn't yours, e.g. *Shared by Kids (sam)*); the list is in that order. Profile names are unique within an account but each account can have its own "Kids". The built-in ones, and any an admin saves with no profile picked, are
everyone's. One a member saves belongs to their profile and only shows on screens using that
profile, and by voice for the Alexa/Google link that uses it, until they **share** it
with everyone on the radio. Its owner (or an admin) can rename, share, unshare or delete it;
removing a profile removes its own. *Built-in moods/scenes* (admins) put back the radio's own and
leave each profile's alone.

Everything is kept and referred to by a **unique id** (built-ins have fixed ones like `party`,
`warm-glow`; new ones get a random one), so renaming keeps moods pointing at their scene and voice
devices stay the same device. **Names don't clash** (ignoring case and spaces): something everyone
sees can't share a name with anything else; a private one only has to avoid everyone's and its
owner's other ones, so two people can each have their own "Reading". Sharing one whose name
someone else uses is refused until it's renamed. A mood and a scene with the same name are fine
in the app; by voice the mood wins. The app checks before sending and the radio checks again and
says why if it refuses.

**Guests** play and pick: any source, station or track, the volume up to their limit, the sleep
timer, and the radio's or shared moods, light looks and sound profiles picked whole. No fine-tuning
(bass, treble, sub, colours, effects, brightness), no place change, no saving or editing, no station
lists or settings. (Limited profiles play the same way and also keep their own choices; see Profile types.)

## No certificate warning: the radio's own name

Once voice control is set up and the voice service has a domain (see `cloud/README.md`), the radio
gets its own internet name, like `9nm4vwa83j7u.r.shantyman.dev`, pointing at its home address, and a
real Let's Encrypt certificate for it. Opened by that name the app shows no warning, guest QR codes
use it (once the radio has checked the name works on your network), and Find my radio links to it.
The key never leaves the radio; the voice service only writes the DNS records for that one name. A
certificate for your own domain (Settings → Certificate) takes precedence.

## Music from Google, Alexa and apps

The WiiM inside is a Google Cast, Alexa Cast/multi-room, AirPlay 2, Spotify Connect and TIDAL
Connect speaker in its own right. Turn on Google Cast and Alexa in the WiiM Home app (Google needs
a WiiM Pro or newer; the Amp Pro is fine), then "Hey Google, play jazz on Shantyman Speaker",
an Alexa multi-room group, or any app's Cast/AirPlay button plays straight to it.

The radio follows along (Setup → Settings → **Music from Google, Alexa and apps**, admins):
- It switches to its streaming source and the screens show "Playing from Google Cast" (or Alexa,
  AirPlay, Spotify…) with the song. Nothing is sent to the WiiM, so the music isn't interrupted.
- **Turn on for it** (on by default): music sent while the radio is off turns it on (no spoken
  announcement), and if that's why it came on, it turns off again after the music has stopped for
  5–60 minutes (15 by default). While off it checks the WiiM every 3 seconds.
- Picking a band or source on the radio (dial, buttons, app, a mood with music) takes over;
  turning the radio off stops the music.
- **Speaker name**: renames the WiiM as Google Home and Alexa see it. Keep it different from the
  radio's voice name ("Shantyman Speaker" vs "Shantyman") so music and radio commands don't collide.

VERIFY on the bench: the LinkPlay mode numbers and "vendor" each app reports (the log prints
`amp: mode N vendor '…'` whenever they change) and `setDeviceName`.

## Alexa and Google Assistant

Voice control from Echo and Nest speakers through your own AWS account: "Alexa, turn on the
Shantyman", "set Shantyman volume to 30", "change the input to Phono on Shantyman", "change the
channel to 101.5", "next on Shantyman", "set Shantyman sleep timer to 30"; "Hey Google, play KEXP
on Shantyman"… The radio connects out to AWS IoT Core (no open ports) and one Lambda function
answers both assistants; it costs pennies a year. The name the assistants use is set in Setup →
Alexa & Google (default **Shantyman**). The same page lists **Alexa** and **Google** separately —
when each was linked and last used — with **Disconnect** for each: that assistant's sign-in stops
working at once (the other keeps going) until you link it again in its own app. Linking codes work
only once. Setup steps, everything you can say and the deploy script:
[cloud/README.md](cloud/README.md).

## Home Assistant

**Setup → Home Assistant**: enter your MQTT broker (e.g. the Mosquitto add-on: host
`homeassistant.local`, port 1883, a Home Assistant user) and *Save and connect*. The radio appears
as **Shantyman Radio** (MQTT discovery) with Power, Volume, Mute, Source and Mood controls,
Play/pause, Next and Previous buttons, and Station / Now playing sensors, for dashboards and
automations ("turn on the radio at 7", "pause when the doorbell rings", "Dinner mood at 6").
Next and Previous step stations on the dial and tracks elsewhere. The Mood list is the radio's and
shared moods (a profile's private mood shows as None) and updates when one is added or renamed.

**Moods can switch your other devices** through Home Assistant: lights, switches and scenes,
Matter devices included (Christmas lights with the Christmas mood). Setup → Home Assistant →
*Switch devices with moods*: Home Assistant's address and a long-lived access token (your
profile in Home Assistant → Security). Then each mood (admins only) can turn up to 8 devices on
or off when it starts, and turn the ones it turned on back off when it ends: when another mood
starts or the radio is switched on or off. The radio calls Home Assistant's REST API from the
home network; the token stays on the radio (never shown again, not in backups, and saving it asks
for your password again). An `https://` address on the home network (`.local`, 192.168.x.x…) is
used without checking its certificate, since Home Assistant there rarely has a real one; any
other address must have a valid certificate. A later build for the custom hardware can switch
Matter devices itself, behind the same mood setting. The radio connects out to the broker, so it still opens no ports; *Encrypted (TLS)* is for
a broker with a real certificate (port 8883). The Source list matches what's connected: TV only with
a TV input set, Phono only with a turntable switched on (it updates by itself when those change).

## Weather alerts and weather radio

The radio checks the **National Weather Service** every two minutes for alerts at its own location
(Setup → Location; US only). Settings are in the app's **Setup → Weather alerts** (admins).

- **Every alert shows on every screen**, whoever is signed in, guests and limited profiles too: a
  banner at the bottom of the display (over the standby clock, the screensaver and full-screen
  visuals) and at the top of the app. Tap it for the details and what to do. It stays until the
  alert expires. Warnings are red, watches amber, the rest quiet.
- **Per kind and per alert type**, choose whether it also **sounds** (the alert tone, then a
  spoken alert), **wakes** the radio (turns it on and keeps it on), **flashes the lights** (red for
  warnings, amber otherwise, radio on or off), and **breaks through quiet hours**. Defaults:
  warnings sound and flash; watches, advisories and statements only show; tornado, flash flood,
  extreme wind, tsunami, hurricane, storm surge, earthquake, civil danger and evacuation alerts
  also wake the radio and break through. Add any NWS alert type to set it on its own.
- **Radio on**: the alert interrupts what's playing, then it carries on. **Radio off**: an alert
  that sounds powers it up just for the alert and turns it off again; one that wakes it turns it on
  and plays the weather radio (if set) for *A woken radio plays the weather radio for* (5 minutes
  to until someone turns it off). Touching any control keeps it on.
- **Alert volume**: one radio-wide volume for alerts, whatever the listening volume or a profile's
  limit; the listening volume comes back after.
- **Quiet hours** (default 10 pm–7 am, every night; days and times are settings): alerts still show
  and flash, but only ones that break through sound or wake it. While the radio is on, someone's
  listening, so alerts sound anyway unless *Also while the radio is on* is set.
- **Silence**: anyone (guests too) can stop the sound from the banner; the alert stays shown.
- **Send a test alert** acts as a Tornado Warning would, with your settings.
- The tone is `data/announce/wx-tone.mp3` (two tones, made with ffmpeg). The spoken alerts are
  announcer clips (`wx-…`) in the chosen voice, or the default voice's if it has none; any can be
  replaced from the app like the mode announcements. Without a clip the tone plays alone.
- **Weather radio**: set your local NOAA Weather Radio stream's address and *Weather radio* appears
  among the sources (and plays when an alert wakes the radio). NOAA doesn't stream its broadcasts;
  volunteers stream many transmitters.
- **Weather band receiver** (the custom board's Si4743; the Si4732 has no weather band): *Weather
  radio* plays the live channel instead of the stream, on the clearest of the seven channels (picked
  once a day) or one you set. While the receiver isn't playing another band it listens, muted, for
  the station's 1050 Hz alert tone; *Alert tone on air* sets what that does (default: wake, play the
  live broadcast at the alert volume, flash, break through quiet hours). The commands follow
  AN332 rev 0.8 and need checking on the bench.
- **Weather receiver (the custom board)**: the main receiver stays the Si4732 (an active part:
  AM, FM, shortwave, longwave, RDS) and a second chip, an Si4743, stays on the weather channel all
  the time (I2C 0x11, SEN low; the Si4732 at 0x63, SEN high; reset on `PIN_WX_RESET`, held low by
  a pull-down until the main one is found). It has no crystal oscillator, so the P4 clocks it: 2 MHz
  on `PIN_WX_CLOCK` (GPIO 36), started before it leaves reset, divided by 64 in the chip
  (REFCLK_PRESCALE) to a 31 250 Hz reference (REFCLK_FREQ). Not 32 kHz: that clock's harmonics put a
  spur exactly on 162.400 MHz and birdies every 64 kHz across the AM band. Its audio goes to an ADC pin (`PIN_WX_AUDIO`, through a
  coupling capacitor and a mid-supply bias) and the radio decodes the station's SAME data itself
  (`lib/core/same_decoder`: 520.83 baud AFSK, three copies voted on) — the Si4707, the only chip
  that did this, is obsolete. An analog switch (`PIN_WX_ROUTE`) puts the weather receiver's audio on
  the WiiM's line input instead of the Si4732's, so *Weather radio* and alerts play live while the
  Si4732 stays on its station. An on-air alert says what it is (*Tornado Warning*) and which
  counties: *On-air alerts for* this county (its SAME code comes from api.weather.gov for the
  radio's location), listed counties, or anywhere the station covers. A matching alert does what its
  alert type is set to (the *On-air alerts* row is the most it may do): the spoken alert, then the
  live broadcast, then straight back to the station (no retuning) when the station sends its end of
  message (or after 10 minutes). The station's tests (Required Weekly and Monthly Test, National
  Periodic Test, Practice/Demo) are their own kind, *Tests*, set like the others, plus whether they
  show on the screens at all (default: only logged; one set to sound also shows, so it can be
  silenced; spoken as "This is a test of the weather alert system"). An alert that sounded on
  air doesn't sound again when the NWS sends it over the internet (and the other way round, the
  broadcast still plays, without the spoken alert). With no SAME decoded (a weak signal), the 1050 Hz
  tone acts as it does with one receiver. The Si4743 is end of life (buy a spare); the decoder works
  with any weather receiver's audio, so it outlives the part.
- **USB SDR weather receiver** (optional, build `pio run -e shantyman-sdr`; the Si4743 is the plan):
  an RTL-SDR dongle (the driver has Blog V4, V4L, V3 and Nooelec SMArt v5 profiles) in the P4's
  high-speed USB host port does the same job as the Si4743. Not the main choice: the tuner chips
  behind these dongles are going end of life too (the Blog V4's R828D ended in May 2026; the V4L is
  a limited run), so it's kept as a fallback for when the Si4743s run out. The driver is
  [esp-rtl-sdr](https://github.com/hardcoreerik/esp-rtl-sdr) (pinned commit; version 0.9.x, early):
  the dongle streams 256 k samples a second tuned 64 kHz below the channel, `lib/core/nbfm` turns
  that into 16 kHz audio (channel filter, FM discriminator), and the same SAME decoder and a 1050 Hz
  tone detector run on it. For the live broadcast its audio goes out of a PCM5102A I2S DAC
  (`PIN_WX_DAC_*`) into the audio switch; without the DAC, alerts still decode and *Weather radio*
  uses the stream address. This build has no Si4743: the DAC takes GPIO 36, the chip's clock pin,
  so it's for a radio without one. Setup → Weather alerts → *Weather receiver*: Automatic (the SDR
  when it's streaming, else the chip), USB SDR, or Si4743 chip, with what each is doing. **Licence:** the
  driver is AGPL-3.0-only (commercial licences from its author), so it's only in the
  `shantyman-sdr` build; a firmware built with it that's shared carries the AGPL's terms. Bench
  checks: a multi-day soak (the driver hasn't had one yet), CPU load with everything else running,
  the dongle's heat inside the cabinet, and the channel-level threshold for picking the clearest
  channel (`wxsdr.cpp`).

## Power cuts (Stage 2.5: the cabinet battery)

With a small LiFePO4 UPS running the radio's core (the controller, both receivers, the I/O expander
and, through a relay, the LED strip), the radio keeps going when the power fails. Set up in **Setup →
Power cut** (admins); wiring in `docs/WIRING.md`; design in the project's `claude/outage-mode.md`.

- **Noticing it:** the main 5 V through a divider into the MCP23017's GPB6. Low for 2 s: out; high for
  10 s: back. Started during a power cut, the radio is on battery from the start.
- **What stops:** the WiiM, the sub, the knobs and the dial motor are dark. The firmware stops polling
  and sending to the WiiM (`net::setAmpAway`), leaves the knob controllers alone, holds the stepper,
  IoT relay, sub relay and input relay pins low, and caps the strip at 800 mA.
- **Alerts:** the board's own speaker (the 8 Ω speaker that came with the P4 board, on its ES8311 codec,
  `src/board_audio.cpp`) plays an alert tone made in the firmware, then the live weather broadcast from
  the Si4743 (the samples already taken at 16 kHz for SAME). The broadcast says what the alert is; the
  spoken clips aren't decoded on the board. An optional PAM8302 on GPB7 plays AM/FM on the battery.
- **Emergency light:** steady warm white, the back-wall glow at the set level (20% by default) and the
  dial at a quarter of that; always, after dark (sunset at the radio's location) or off. It steps down
  as the battery runs low: half below 50%, the dial alone below 25%, off below 10%. Any key on the
  radio turns it on or off (or silences an alert that's sounding); so does the banner in the app.
  With it off, an optional faint blink every 10 s shows where the radio is; below 25%, the dial gives
  one slow amber breath a minute.
- **The battery:** an INA219 at 0x41 on the UPS's 12 V output counts watt-hours against the usable size
  set in Setup (40 Wh by default); without one the draw is estimated. The app shows the time left at
  the recent draw. The battery's taken as full at the first outage and refills at about a fifth of its
  size an hour on mains.
- **Back on the mains:** the knobs are found again and sent their feel, the dial homes, the relays go
  back to what the radio wants, a broadcast that's playing moves back to the WiiM, and a radio that
  was on plays its source again once the WiiM answers.
- **Bench checks (VERIFY):** the codec's pins on the POE-ETH board (GPIO 9, 10, 12, 13; amp enable 53),
  its volume and the speaker's level; the mains sense's 2 s; the I2C bus with the knobs unpowered (the
  TCA4307); a full discharge against the time-left estimate; the dial homing after the power's back.

## Guests (no app, no password)

Guests scan a QR code and get a remote in their phone's browser: the **QR button** at the top of
the now-playing display, the code in the app's **Setup → Guests** (with *Print a card* to leave
out), or a printed card or NFC sticker inside the lid. The code opens
`http://<radio IP>/guest?k=<code>` (the code means a printed card keeps working even if you
later limit guests to QR-code holders), which loads the display page in guest mode.

- Guests can turn it on and off, change the source and station, play/pause, skip, pick moods, light
  looks and sound profiles, and set the volume, up to a limit you choose (*Loudest guests can set*). Settings, stations and everything
  else stay with the owner: the radio only takes those commands on the password-protected socket.
  Guests also get your saved stations and the music library to pick from.
- **Guest QR codes**: the QR button on the display, and *Show a QR code* in the app's Setup → Guests,
  make a **new code every time**, good for 24 hours from when it was shown (*Each code works for*, admins:
  1 hour to 1 week, or *Never* — then the QR keeps showing the same code, like a printed card, and
  its guests stay signed in 90 days at a time; changing it moves every live code's end). Guests who scanned it stay signed in
  until it runs out and are signed out then; a photo or forwarded link stops working at the same
  time. A QR left open on a wall screen refreshes every hour. The radio keeps a short list of the
  codes it issued (id, code, issue time, which account asked; up to 50, dropped as they run out):
  admins see the live ones under the QR and can *Cancel* one, which signs its guests out. *Sign out
  all guests* ends every code at once (saved links keep theirs). *Print a card* prints a fresh code
  with its end time on it, for an evening; for a card that lasts, use a saved link. A code made
  before the radio knows the time counts from its start-up and gets a real date once the clock is
  set (such a code doesn't survive a restart). Guests' remotes have no QR button: only the
  household's screens hand out codes.
- **Saved guest links** (admins, Settings → Guests): named links for people who come back —
  "Grandma", "Babysitter", a card by the door. Each has its own code and an expiry (1 week,
  1 month, 3 months, 1 year or never), keeps working whatever happens to the QR codes, and has its own
  QR code, *Copy link*, *Print a card* (best from a PC signed in as an admin; it opens the browser's print dialog) and *Remove*. Guests who came in through one stay signed in until it
  expires or is removed (90 days at a time; a restart doesn't sign them out). Up to 20; turning
  guest access off signs everyone out, saved links included.
- Guests need the code in the QR (the link carries it). *Anyone on the Wi-Fi* (off by default)
  would let anyone on your network open `shantyman.local/guest` without it.
- Optional Wi-Fi code: in the display's ⚙ Settings → Guests, enter your (guest) network and the QR
  sheet shows a second code that joins the phone to the Wi-Fi first. It's saved on that screen only.
- **Guests on an isolated guest network**: allow just the radio. In the router (or firewall), add a
  rule from the guest network/VLAN to the radio's fixed IP, **TCP port 443** only — the page, the
  library, station lists and the live WebSocket (`/wsg`) all use it; allow the replies
  (established/related). Nothing else is needed: guests never talk to the WiiM or the media server,
  the radio does that for them. Nothing else is open on the radio.
  `shantyman.local` doesn't cross networks (mDNS stays on one subnet), so guests use the QR code or the
  IP. Album art reaches guests too: the radio fetches it and serves it from its own address.
- The QR uses the radio's IP address, which works on every phone (some Android browsers don't
  resolve `.local` names). Give the radio a fixed address in your router (DHCP reservation) so a
  printed card doesn't go stale.

## Picking a station from the display

On **Radio**, tap the artwork tile on the now-playing display (it says *☰ Stations*) for your
saved AM / FM / SW stations, with AM · FM · SW tabs, favorites first (or by frequency or name),
and a search box; tap one to tune. On **Internet radio** the same tile (and the source name in
the app) lists your saved internet stations in their saved order. The lists are the ones the
app's Stations tab edits.

## Music library (USB drive and media servers)

On the **USB** or **Library** source, tap the source name in the app (where the frequency
shows) or the artwork tile on the now-playing display to pick an album or song.

- **Library** finds media servers on the network over UPnP/DLNA: Plex (turn on Settings → DLNA →
  *Enable the DLNA server*), Jellyfin (DLNA plugin), Emby, MiniDLNA/ReadyMedia, and most NAS boxes
  (Synology, QNAP, Asustor…). Browse the server's own folders (Music → Albums, Artists…). Every list can be
  searched (all words, across title, artist and album), filtered (folders/tracks, or one artist)
  and sorted (default order, name A–Z/Z–A, artist, album, longest/shortest, most items; "The"
  is ignored, and your sort is remembered); searching a long folder loads the rest of it first. Then tap a track to play from there to the end of the album, or *Play all*. The
  controller serves the album as an .m3u (`/api/lib/queue.m3u`) and tells the WiiM to play it
  (`setPlayerCmd:m3u:play` — VERIFY on the bench).
- **USB** lists the drive plugged into the WiiM (`getLocalPlayList`, titles from
  `getFileInfo`, up to the WiiM's limit of about 124 files), grouped by album, with *All songs*.
  Tapping a track plays it with `setPlayerCmd:playLocalList` (VERIFY).
- The last server used is remembered; *Search again* looks for new ones. Requests run on their own
  task so the radio keeps responding (`/api/lib/discover`, `/browse`, `/usb`, `/play`, `/usbplay`,
  then poll `/api/lib`).
- Other kinds of library (Plex's own API, Subsonic/Navidrome) can be added behind the same requests.

## One page for every screen

`https://shantyman.local` opens the now-playing page on every device: phones, tablets, TVs and
computers. **Settings** (in the profile menu, or ⚙ when not signed in) is one sheet with a list of
sections down the left side: **This screen** (screen, screensaver, visualizer, theme, effects) and,
for members and admins, **Radio** (notifications, sound, stations, guests, schedules, lights, smart home,
people & access, hardware — controls, dial calibration and the hardware test — and system — firmware,
network, diagnostics, backup and accessibility). On a narrow screen, such as a phone held upright, the list fills the
sheet and each section opens as its own page with a Back arrow.
Each radio tab shows just that part of the remote, inside the same sheet, and nothing appears in
two places; Notifications has its own page (first under Radio, also opened from the profile menu), where each alert has a Dismiss button and a button to the setting that fixes it. The panel is the remote page itself
(`index.html`), loaded into the now-playing page and sharing its connection to the radio, so
there is one set of features to maintain; `/index.html` still opens it on its own. Guests get the
same page with guest controls and no ☰.

## Now-playing display (optional)

Any tablet, old phone or smart-TV browser on the same network can be a wireless display:
open `http://shantyman.local/display.html` (or the radio's IP), sign in once with the app
password, and add it to the home screen for full screen. Setup → Settings has an Open
button for it.

- Shows the source, station and frequency, track, artist, album and artwork (from the WiiM's
  `getMetaInfo`, fetched when the track changes — VERIFY on the bench). Internet radio with no
  track art shows the station's logo from the Radio Browser directory. With no artwork it shows
  the frequency or a source icon. The radio downloads each picture once (images up to 600 KB) and
  serves it at `/api/art`, because a lot of artwork is plain HTTP, which browsers won't show on the
  radio's HTTPS pages. Only the picture for what's playing is ever fetched.
- On Bluetooth, USB and the network library, a progress bar under the track shows elapsed and
  remaining time; tap or drag it to seek. It comes from the WiiM's `curpos`/`totlen` and
  `setPlayerCmd:seek` (VERIFY on the bench — Bluetooth phones may not report a length, and then
  the bar stays hidden).
- A visualizer below: spectrum bars, an analog VU meter or the radio's dial with its pointer.
  Tap it to switch. It is fed ~20 times a second from the music input (PCM1808); without it,
  or when nothing is playing through the radio's amp, the bars breathe softly.
- Controls: power sits at the top left and asks before turning the radio off; the source name in
  the header (e.g. "Radio ▾") opens the source menu, with AM / FM / SW beside it on Radio. In Radio
  mode the artwork tile has tune (‹ ›, hold to repeat) and seek (⏮ ⏭) buttons along its bottom;
  on Internet radio it has just ⏮ ⏭ to step through your stations.
  Smaller previous / play-pause / next buttons sit centered under the track progress (tracks on Bluetooth, USB and the library). The header is one row in every layout: power and
  the source button at the left (it names the band too, "Radio · FM"; its menu lists Radio AM, FM
  and SW with the other sources), "Shantyman" above the clock in the middle, then volume, guest QR
  and the profile at the right. The profile button's menu holds Settings and Notifications (a red dot on it when
  something needs attention) and switching profile; signed out or as a guest, ⚙ shows instead. On a
  phone in portrait the buttons are a little smaller and the profile shows as your initial; on the
  smallest phones (or with the QR button turned off) the guest QR is in the profile menu instead; with guest access off it isn't shown anywhere. The speaker button drops down the volume slider (flat on a
  wide screen, upright on a narrow one) with − / + (hold to keep going) and mute; it shows the
  level for a moment while it changes. All controls are always shown; add
  `?controls=0` to hide them (a look-only display), `?viz=vu` to pick the starting visualizer.
- With the radio off it dims to a slowly drifting clock to spare the screen.
- **Full-screen visualizations**, Winamp style: tap ⛶ above the visualizer. Swipe or use ‹ › to
  change effect, 🔀 to change every 30 s, ✕ (or Esc) to close; tap to show the controls. Built in:
  Spectrum, Liquid Drop (Milkdrop-style feedback), Warp Drive, Fireworks, Sunburst, Plasma, Studio
  VU, Magic Eye (a 6E5 tuning tube), Ripples, Cover Glow (album art), Lava Lamp, Oscilloscope and
  Neon Tunnel. They follow the music input (PCM1808), and drift gently without it.
- **Settings** (⚙ between the volume and the clock), in five pages (Screen, Screensaver,
  Visualizer, Theme, Effects) and saved in that browser so each screen keeps its own: the page's visualizer, which full-screen effects are on (with ▶ to try each),
  auto-change and how often, the screensaver's delay and effect (random, last used or a set one),
  12/24-hour clock, the anti-burn-in drift, and a dim clock or a black screen when the radio is off.
  **Theme**: eight presets (Shantyman walnut, Black Bakelite, Art Deco teal, Catalin red, Magic-eye
  green, Midnight blue, Night dim red, Ivory light), and any of the eight colours (background,
  panels, raised panels, lines, text, quiet text, accent, glow) can be changed on top of a preset;
  the page, the library sheet and the visualizer all follow it.
- **Screensaver**: pick 1 minute to 1 hour in settings or the full-screen menu (or `?saver=5`); after that long
  without a touch while something plays, the visualizer takes over, and a tap brings the page back.
  `?fx=plasma` opens straight into an effect.
- **Your own effects**: they are plug-ins. Upload a `vis-custom.js` under Setup → **Your own visuals** (admins), or put one on the radio's file system next to
  `display.html` and register as many as you like:

  ```js
  ShantymanVis.register({ id: 'pulse', name: 'Pulse', author: 'me',
    init(env) { env.state.r = 0; },
    frame(env) {            // env: ctx, w, h, t, dt, music {level, bass, mid, treble, bands[8], beat}, np, hue
      const { ctx, w, h, music } = env;
      ctx.fillStyle = 'rgba(0,0,0,.2)'; ctx.fillRect(0, 0, w, h);
      env.state.r = music.beat ? 1 : env.state.r * 0.95;
      ctx.fillStyle = `hsl(${env.hue},90%,60%)`;
      ctx.beginPath(); ctx.arc(w / 2, h / 2, (0.1 + music.level * 0.3 + env.state.r * 0.1) * h, 0, 7); ctx.fill();
    } });
  ```

  The full API is at the top of `data/vis.js`; the built-ins in `data/vis-plugins.js` are good
  starting points.
- Browsers only keep the screen awake on secure pages, so use the tablet's own setting
  (never sleep while charging) or a kiosk app such as Fully Kiosk Browser on Android, or
  Guided Access on an iPad.
