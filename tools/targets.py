# Extra USB targets for the radio (env shantyman). What each way of flashing keeps:
#
#   pio run -e shantyman -t upload            firmware only: every setting is kept
#   pio run -e shantyman -t uploadfs          the web files. Over USB this rewrites the whole
#                                             partition, settings files too (accounts, sign-ins,
#                                             stations, certificates, calibration), but the radio
#                                             keeps its own copy of them in its downloads space and
#                                             puts them back when it starts. The copy follows each
#                                             change within 20 s, so wait that long after a change
#                                             before uploading. Wi-Fi and the other saved settings
#                                             aren't in the partition and stay. (Updates from the
#                                             app or env shantyman-ota keep the files directly.)
#   pio run -e shantyman -t reset_settings    back to new, for testing: erases the saved settings
#                                             and the settings files, then puts the web files back.
#                                             The radio opens its setup network. Firmware and
#                                             downloads (voices, scene packs) stay.
#   pio run -e shantyman -t update_c6         the Wi-Fi co-processor's firmware, over the cable
#                                             (see below). Settings are kept.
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


# ---- pio run -e shantyman -t update_c6
# The Wi-Fi co-processor (an ESP32-C6) has no USB port of its own on this board. This sends its
# firmware down the radio's USB cable: the radio checks it and passes it on, then restarts. The
# version is the one this build's Wi-Fi driver expects; the file comes from Espressif and is kept
# in .pio/c6/ so it downloads once. Settings are kept.
def c6_version(env):
    import glob
    import re
    libs = env.PioPlatform().get_package_dir("framework-arduinoespressif32-libs") or ""
    hits = glob.glob(os.path.join(libs, env.subst("$BOARD_MCU"), "include", "*esp_hosted*", "host",
                                  "esp_hosted_host_fw_ver.h"))
    if not hits:
        return None
    text = open(hits[0]).read()
    nums = [re.search(r"#define\s+ESP_HOSTED_VERSION_%s_1\s+(\d+)" % k, text) for k in ("MAJOR", "MINOR", "PATCH")]
    return ".".join(m.group(1) for m in nums) if all(nums) else None


def update_c6(source, target, env):
    import hashlib
    import time
    import urllib.request
    import serial  # comes with PlatformIO

    ver = c6_version(env)
    if not ver:
        print("Couldn't tell which co-processor firmware this build expects")
        return 1
    folder = os.path.join(env.subst("$PROJECT_DIR"), ".pio", "c6")
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, "esp32c6-v%s.bin" % ver)
    if not os.path.exists(path):
        url = "https://espressif.github.io/arduino-esp32/hosted/esp32c6-v%s.bin" % ver
        print("Downloading %s" % url)
        with urllib.request.urlopen(url, timeout=60) as r:
            data = r.read()
        open(path + ".part", "wb").write(data)
        os.replace(path + ".part", path)
    data = open(path, "rb").read()
    if data[:1] != b"\xe9":
        print("%s isn't a firmware image; delete it and try again" % path)
        return 1
    sha = hashlib.sha256(data).hexdigest()
    print("Co-processor firmware %s: %d bytes, SHA-256 %s" % (ver, len(data), sha))

    env.AutodetectUploadPort()
    port = env.subst("$UPLOAD_PORT")
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0.5
    s.dtr = s.rts = False  # opening the port mustn't reset the radio
    s.open()
    buf = b""
    seen = []  # the radio's other output, shown if something goes wrong

    def reply(wait):
        nonlocal buf
        end = time.time() + wait
        while time.time() < end:
            buf += s.read(s.in_waiting or 1)
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                line = line.decode("utf-8", "replace").strip()
                if "C6> " in line:
                    return line.split("C6> ", 1)[1]
                if line:
                    seen.append(line)
                    del seen[:-12]
        return None

    try:
        print("Waiting for the radio on %s" % port)
        got = None
        for _ in range(12):  # the radio may still be starting up
            s.write(("\nC6UPDATE %d %s\n" % (len(data), sha)).encode())
            got = reply(5)
            if got:
                break
        if got != "READY":
            print("The radio didn't answer" if got is None else "The radio said: " + got)
            return 1
        sent, step, shown = 0, 1024, -1
        while sent < len(data):
            s.write(data[sent:sent + step])
            got = reply(30)
            if got is None or not got.startswith("OK "):
                print("\nStopped at %d bytes: %s" % (sent, got or "no answer"))
                print("The radio's last lines:\n  " + "\n  ".join(seen))
                return 1
            sent = int(got[3:])
            pct = sent * 100 // len(data)
            if pct != shown:
                print("\rSending %d%%" % pct, end="", flush=True)
                shown = pct
        print()
        got = reply(60)
        if got != "DONE":
            print("The radio said: %s" % (got or "nothing"))
            return 1
        print("Done: the radio is restarting with the new co-processor firmware")
        return 0
    finally:
        s.close()


env.AddCustomTarget(  # noqa: F821
    name="update_c6",
    dependencies=None,
    actions=[update_c6],
    title="Update Wi-Fi co-processor",
    description="Send the Wi-Fi co-processor (ESP32-C6) its firmware over the USB cable",
)
