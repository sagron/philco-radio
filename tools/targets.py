# Extra USB targets for the radio (env shantyman). What each way of flashing keeps:
#
#   pio run -e shantyman -t upload            firmware only: every setting is kept
#   pio run -e shantyman -t uploadfs          the web files. Over USB this rewrites the whole
#                                             partition, so the settings files in it go (accounts,
#                                             stations, certificates, calibration); Wi-Fi and the
#                                             other saved settings stay. (Updates from the app or
#                                             env shantyman-ota keep the files.)
#   pio run -e shantyman -t reset_settings    back to new, for testing: erases the saved settings
#                                             and the settings files, then puts the web files back.
#                                             The radio opens its setup network. Firmware and
#                                             downloads (voices, scene packs) stay.
#
# The partition offsets are read from the board's partition table, so they follow it if it changes.
import csv
import os

Import("env")  # noqa: F821  (provided by PlatformIO)


def partitions(env):
    path = os.path.join(env.subst("$PROJECT_DIR"), env.GetProjectOption("board_build.partitions"))
    out = {}
    with open(path, newline="") as f:
        for row in csv.reader(line for line in f if line.strip() and not line.lstrip().startswith("#")):
            row = [c.strip() for c in row]
            if len(row) >= 5:
                out[row[0]] = (row[3], row[4])
    return out


def reset_settings(source, target, env):
    parts = partitions(env)
    env.AutodetectUploadPort()
    port = env.subst("$UPLOAD_PORT")
    esptool = '"%s"' % env.subst("$UPLOADER")  # esptool itself (an .exe on Windows)
    base = esptool + " --chip " + env.subst("$BOARD_MCU") + (' --port "%s"' % port if port else "")
    for name in ("nvs", "spiffs"):  # saved settings, then the settings files (with the web files)
        off, size = parts[name]
        print("Erasing %s (%s bytes at %s)" % (name, size, off))
        if env.Execute(base + " erase-region %s %s" % (off, size)):
            return 1
    print("Putting the web files back")
    return env.Execute('"%s" -m platformio run -e %s -t uploadfs' % (env.subst("$PYTHONEXE"), env.subst("$PIOENV")))


env.AddCustomTarget(  # noqa: F821
    name="reset_settings",
    dependencies=None,
    actions=[reset_settings],
    title="Reset settings",
    description="Erase the radio's saved settings and settings files (firmware and downloads stay)",
)
