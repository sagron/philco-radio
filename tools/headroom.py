#!/usr/bin/env python3
"""How full the firmware is, for CI: flash for the program (against its OTA slot), RAM, and the web
files (against the filesystem partition). Warns at 85%, flags at 95%, fails only if it can't fit.

  python3 tools/headroom.py --env shantyman --log build.log
Writes a table to $GITHUB_STEP_SUMMARY when it's set.
"""
import argparse, glob, os, re, sys

WARN, BAD = 85.0, 95.0


def size(v):
    v = v.strip()
    if not v:
        return 0
    m = re.fullmatch(r"(0x[0-9a-fA-F]+|\d+)([KkMm]?)", v)
    if not m:
        return 0
    n = int(m.group(1), 0)
    return n * {"": 1, "k": 1024, "m": 1024 * 1024}[m.group(2).lower()]


def partitions(name):
    """(app slot size, filesystem size) from the partition table platformio.ini names."""
    places = [name] + glob.glob(os.path.expanduser(f"~/.platformio/packages/framework-arduinoespressif32*/tools/partitions/{name}"))
    for p in places:
        if os.path.isfile(p):
            app = fs = 0
            for line in open(p):
                line = line.split("#")[0].strip()
                if not line:
                    continue
                cols = [c.strip() for c in line.split(",")]
                if len(cols) < 5:
                    continue
                kind, sub, sz = cols[1], cols[2], size(cols[4])
                if kind == "app" and not app:
                    app = sz
                if kind == "data" and sub in ("spiffs", "littlefs", "fat") and not fs:
                    fs = sz
            return app, fs, p
    return 0, 0, None


def pio_setting(env, key):
    try:
        text = open("platformio.ini").read()
    except OSError:
        return None
    block = re.search(rf"^\[env:{re.escape(env)}\](.*?)(?=^\[|\Z)", text, re.S | re.M)
    for src in (block.group(1) if block else "", text):
        m = re.search(rf"^{re.escape(key)}\s*=\s*(\S+)", src, re.M)
        if m:
            return m.group(1)
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--env", default="shantyman")
    ap.add_argument("--log", help="the pio build output (for its RAM line)")
    ap.add_argument("--data", default="data")
    a = ap.parse_args()

    rows, worst, fails = [], 0.0, False
    app, fs, table = partitions(pio_setting(a.env, "board_build.partitions") or "default.csv")

    def row(what, used, total, note=""):
        nonlocal worst, fails
        if not total:
            rows.append((what, f"{used:,} bytes", "?", "?", "size unknown"))
            return
        pct = 100.0 * used / total
        worst = max(worst, pct)
        flag = "ok"
        if used > total:
            flag, fails = "DOESN'T FIT", True
        elif pct >= BAD:
            flag = "nearly full"
        elif pct >= WARN:
            flag = "getting full"
        rows.append((what, f"{used:,}", f"{total:,}", f"{pct:.1f}%", flag + (f" ({note})" if note else "")))
        if flag != "ok":
            kind = "error" if flag in ("DOESN'T FIT", "nearly full") else "warning"
            print(f"::{kind}::{what} is {pct:.1f}% full ({used:,} of {total:,} bytes)")

    fw = f".pio/build/{a.env}/firmware.bin"
    if os.path.isfile(fw):
        row("Program (one OTA slot)", os.path.getsize(fw), app, "an update needs it to fit one slot")
    if a.log and os.path.isfile(a.log):
        m = None
        for line in open(a.log, errors="replace"):
            m = re.search(r"RAM:.*?used (\d+) bytes from (\d+) bytes", line) or m
        if m:
            row("RAM (static, internal)", int(m.group(1)), int(m.group(2)))
    if os.path.isdir(a.data):
        used = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs_ in os.walk(a.data) for f in fs_)
        row("Web files and clips", int(used * 1.1), fs, "with ~10% filesystem overhead")

    out = ["| | Used | Of | | |", "|---|---:|---:|---:|---|"] + [f"| {' | '.join(r)} |" for r in rows]
    if table:
        out.append(f"\nPartition table: `{os.path.basename(table)}`. Warns at {WARN:.0f}%, flags at {BAD:.0f}%.")
    text = "### Firmware headroom\n\n" + "\n".join(out) + "\n"
    print(text)
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as f:
            f.write(text)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
