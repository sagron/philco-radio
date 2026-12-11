# Settings across updates

What happens to the radio's settings when the firmware or web files change, and the rules for
changing how they're saved. The code is `lib/core/settings_registry.h` (the list),
`src/settings.cpp` (the copy, the backup file, the steps) and `tools/check_settings.py` (the check).

## Every setting is one of three kinds

Everything the radio saves is listed in `lib/core/settings_registry.h`: each NVS key (by namespace
and key) and each file on the web-files partition (or a folder of them).

| Kind | Kept across updates | In the backup file | Example |
|---|---|---|---|
| **Backup** | Yes | Yes | stations, calibration, accounts, profiles, lights, moods, certificate |
| **Carry** | Yes | No, and the list says why | Wi-Fi name and password, sign-ins, your recordings |
| **Drop** | Not promised | No, and the list says why | timers, status lines, caches the radio fills again |

NVS keys survive every update whatever their kind, so for a key *Drop* only means "not backed up".
Files are different: an update of the web files replaces the whole partition, and only Backup and
Carry files are put back.

Anything not listed counts as Drop, so a setting nobody listed would be lost at the next web-files
update and missing from backups. The check stops that from happening (see "Adding a setting").

## What survives what

| What happens | NVS keys | Backup and Carry files | Drop files |
|---|---|---|---|
| Firmware update (from GitHub, or a laptop upload) | Kept | Kept | Kept |
| Web-files update (from GitHub, or a laptop upload) | Kept | Held in memory, written back | Lost |
| USB `pio run -t upload` (firmware) | Kept | Kept | Kept |
| USB `pio run -t uploadfs` (web files) | Kept | Put back from the radio's own copy at the next start | Lost |
| Restoring a backup | Backup keys in the file replace the radio's | Backup files in the file replace the radio's | Kept |
| Going back to an older version (automatic, or an older build) | Kept | Kept | Kept |
| `pio run -t erase` | Gone | Gone, the copy too | Gone |

After a USB `uploadfs` the app says the files were put back. The copy follows a change within
20 seconds (signing in included), so a change made in the last 20 seconds can be missing, and a radio that has run for less than 90 seconds since it was set up has no copy yet: restore a
backup then.

**Never move the `nvs`, `spiffs` or `extras` partitions** in `partitions_32mb.csv`. Moving or
resizing `nvs` loses every setting; moving `spiffs` formats the web files (they come back from the
copy); moving `extras` loses downloads and the copy. Updates from GitHub can't change the layout
anyway: only a USB flash can.

## The radio's own copy

90 seconds after it starts, every 10 minutes after that, and 20 seconds after a Backup or Carry file
is saved, the radio copies every Backup and Carry file into `/settings` on its extras partition, and removes from the copy what's gone from the
web files. A file is skipped if copying it would leave less than 256 KB for downloads. Updates and
USB flashes never touch the extras partition.

To tell when the web files were replaced from outside, the radio keeps a random id in NVS
(`settings/id`) and the same id in the file `/settings-id`. A web-files update carries the file
over; a USB `uploadfs` doesn't. If the two don't match at start, the radio puts every file back
from its copy before anything reads them, then writes the file again.

## Adding a setting

1. Save it with `Preferences`, or as a file with `settings::saveJson()` or `settings::saveFile()`,
   and read a JSON file back with `settings::loadJson()` (`src/settings.h`). Those write each file
   whole or not at all (to `path.tmp`, then renamed over the old one), and refuse to save a JSON
   document that ran out of memory while it was filled, or a file that couldn't be read for lack
   of memory (until the radio restarts), so a short file never replaces a good one.
2. List it in `lib/core/settings_registry.h` as Backup, Carry or Drop. Carry and Drop need a
   reason. Most settings are Backup; Carry is for what must never leave the radio (passwords,
   tokens, sign-ins) or is too big for the backup file; Drop is for what the radio works out again.
3. Run `python3 tools/check_settings.py` (CI runs it on every build). It fails if the firmware saves
   a key or file the list doesn't have, and names any listed entry it can't find in the code.

The check reads the source for `Preferences` namespaces and keys, `nvs_open`, key names built with
`snprintf`, files saved with `saveJson()` or `saveFile()`, and files written or renamed on `LittleFS`. When a name is worked out at run time, add a
note on that line, or on its own line above the block, saying where it goes:

- `// settings: /profiles/` (a path or key the list has),
- `// settings: callers of writeJson()` (the check looks at each call's literal argument instead),
- `// settings: elsewhere (the extras partition)` (not saved in NVS or on the web files).

Nothing else is needed: backups, restores, updates and the copy all work from the list.

## Changing how a setting is saved

These rules keep three things working: updates, restoring a backup made on an older version, and
going back to an older version.

- **Never reuse a key or a file name for something else, and never change a key's type.** An older
  firmware, or an older backup, would read the new value the old way.
- **Adding a field to a JSON file is free.** Read it with a default (`o["field"] | 10`), so files
  saved before it work; older firmware ignores fields it doesn't know.
- **A new meaning gets a new name.** Read the new key, and if it isn't there, read the old one and
  convert it. Keep the old one listed (as Drop, "copied into … at start") while any code reads it.
- **Add a step only when saved data has to be rewritten** (a file split in two, a key moved to
  another namespace). Steps are in `STEPS` in `src/settings.cpp`. Each one:
  - raises `settings::VERSION` by one, and is listed with the version it brings settings to;
  - must be safe to run twice (it runs again after a restore, or after going back and updating
    again);
  - should leave what the previous version reads in place where it can, so going back still works.
- **Removing a setting:** stop reading it and take it out of the list (the check names entries it
  can't find in the code). Its NVS key stays until a step or the code erases it; a restore skips it, since only
  listed Backup keys are restored.

## Restoring a backup

The backup file (`GET /api/backup`, format 2) holds every Backup key and file, plus the version of
the settings that made it:

```json
{"app": "shantyman-radio", "format": 2, "firmware": "v0.3.0", "created": "...",
 "settingsVersion": 1,
 "nvs":  {"namespace": {"key": ["type", value]}},
 "json": {"/stations.json": {...}},
 "text": {"/tls/cert.pem": "..."},
 "b64":  {"/some/file.bin": "..."}}
```

Restoring writes the Backup keys and files in it, sets `settings/ver` to the backup's version and
restarts the radio. The steps since that version then run at start, so **a restore is the same as
an update from the version that made the backup**: a backup from any earlier version works as long
as the steps cover it. Keys and files that aren't in the backup are left as they are.

A restore is refused, with nothing written, if the backup has an accounts file with no accounts in
it (that would lock everyone out). A certificate that doesn't match its key is skipped, and the
radio keeps its own. When the backup has accounts, everyone signs in again.

A backup from a newer version is restored too, and the app says the settings came from a newer
firmware. Backups from before format 2 are restored field by field, the old way.

## Going back to an older version

After a failed update the radio goes back to the version it had; you can also flash an older build
over USB. Settings and files stay. The older firmware ignores keys it doesn't know and reads files
with defaults for fields it doesn't know. If the settings were saved by a newer version, the app
says so, and the radio notes the older version, so updating again runs the newer steps once more.

## Not in the backup file

The Wi-Fi name and password, the password between the radio's front end and its API, the Home
Assistant access token, the upload tokens, who's signed in, guests' codes and your recordings
(`/announce/custom/`: keep your originals). All of these are Carry, so updates keep them. The
radio works out the rest again (stream checks, local stations, timers).

## Starting over

`pio run -e shantyman -t erase`, then `pio run -e shantyman -t upload` and
`pio run -e shantyman -t uploadfs`. This removes everything, the copy included: the radio starts as
new, with the setup network.
