#!/usr/bin/env python3
"""The announcer's phrases and broadcast polish (shared with tools/gen_elevenlabs.py, which made
the voices built into the radio), and clips for them made with the Kokoro neural text-to-speech
model (82M parameters, Apache-2.0 weights), for a downloadable voice (tools/audio_packs.py).
The samples job in .github/workflows/announce.yml runs it there, because it downloads the model
from Hugging Face; locally: pip install kokoro soundfile, apt install espeak-ng ffmpeg.

  gen_announcements.py --voices am_michael,af_heart,... --out voices-src   (one folder per voice)
  gen_announcements.py --voice am_michael --out somewhere                (clips straight into it)

Each clip gets a light broadcast polish: rumble and hiss cut, gentle compression, and the same
loudness for every clip. Any clip can still be replaced from the app.
"""
import argparse, os, re, subprocess, tempfile

CLIPS = [  # id, words as the announcer says them (the app lists them too: CLIPS in data/index.html)
    ("am", "A.M. Radio"), ("sw", "Shortwave"), ("fm", "F.M. Radio"), ("phono", "Phonograph"),
    ("bluetooth", "Bluetooth"), ("usb", "Music from U.S.B."), ("network", "Music library"),
    ("internet", "Internet radio"), ("tv", "T.V."),
    # Other changes ("Announce other changes"; EVENTS in src/announce.cpp), said over what's playing.
    ("power-on", "Power on."), ("power-off", "Power off."), ("mute-on", "Sound off."), ("mute-off", "Sound on."),
    ("vol-up", "Volume up."), ("vol-down", "Volume down."),
    ("sleep-15", "Sleep timer, fifteen minutes."), ("sleep-30", "Sleep timer, thirty minutes."),
    ("sleep-60", "Sleep timer, one hour."), ("sleep-on", "Sleep timer set."), ("sleep-off", "Sleep timer off."),
    ("pairing", "Bluetooth pairing, ready to connect."), ("lights-on", "Lights on."), ("lights-off", "Lights off."),
    ("restart", "Restarting."),
    # Weather alerts (lib/core/wx_alerts.cpp): spoken after the alert tone; the details are on the screens.
    ("wx-alert", "Weather alert. Please check the screen for details."),
    ("wx-tornado-warning", "Tornado warning. Take shelter now."),
    ("wx-tornado-watch", "Tornado watch for this area."),
    ("wx-severe-thunderstorm-warning", "Severe thunderstorm warning."),
    ("wx-severe-thunderstorm-watch", "Severe thunderstorm watch for this area."),
    ("wx-flash-flood-warning", "Flash flood warning. Move to higher ground."),
    ("wx-flood-warning", "Flood warning."),
    ("wx-extreme-wind-warning", "Extreme wind warning. Take shelter now."),
    ("wx-hurricane-warning", "Hurricane warning."),
    ("wx-tropical-storm-warning", "Tropical storm warning."),
    ("wx-winter-storm-warning", "Winter storm warning."),
    ("wx-blizzard-warning", "Blizzard warning."),
    ("wx-ice-storm-warning", "Ice storm warning."),
    ("wx-heat-warning", "Extreme heat warning."),
    ("wx-high-wind-warning", "High wind warning."),
    ("wx-tsunami-warning", "Tsunami warning. Move to high ground or inland now."),
    ("wx-civil-danger-warning", "Civil danger warning."),
    ("wx-evacuation", "Evacuation order. Please check the screen for details."),
    ("wx-test", "This is a test of the weather alert system. No action is needed."),
]
MODES = ("am", "sw", "fm", "phono", "bluetooth", "usb", "network", "internet", "tv")
# Spelled out phonetically (the model's own phoneme set, misaki) so every voice says each word
# the same way. The main fix: the model reads the last "o" of "radio" unstressed and cuts it
# short ("radi'"); full stress and two length marks (ˈOːː, British ˈQːː) let it ring out.
# Words ending in a vowel ("library", "U.S.B.") get a length mark too, "-wave", "-graph" and
# "-tooth" a secondary stress, and "A.M." is two separate, stressed letters (run together it can
# sound like "aim"). a = American voices, b = British voices.
PHONEMES = {
    "a": {"am": [("A.M.", "ˈA ˈɛm"), ("Radio", "ɹˈAdiˈOːː")], "sw": [("Shortwave", "ʃˈɔɹtwˌAv")],
          "fm": [("F.M.", "ˌɛfˈɛm"), ("Radio", "ɹˈAdiˈOːː")], "phono": [("Phonograph", "fˈOnəɡɹˌæf")],
          "bluetooth": [("Bluetooth", "blˈutˌuθ")],
          "usb": [("Music", "mjˈuzɪk"), ("from", "fɹʌm"), ("U.S.B.", "jˌuˌɛsbˈiː")],
          "network": [("Music", "mjˈuzɪk"), ("library", "lˈIbɹˌɛɹiː")],
          "internet": [("Internet", "ˈɪntəɹnˌɛt"), ("radio", "ɹˈAdiˈOːː")], "tv": [("T.V.", "tˌiːvˈiːː")]},
    "b": {"am": [("A.M.", "ˈA ˈɛm"), ("Radio", "ɹˈAdiˈQːː")], "sw": [("Shortwave", "ʃˈɔːtwˌAv")],
          "fm": [("F.M.", "ˌɛfˈɛm"), ("Radio", "ɹˈAdiˈQːː")], "phono": [("Phonograph", "fˈQnəɡɹˌɑːf")],
          "bluetooth": [("Bluetooth", "blˈuːtˌuːθ")],
          "usb": [("Music", "mjˈuːzɪk"), ("from", "fɹɒm"), ("U.S.B.", "jˌuːˌɛsbˈiːː")],
          "network": [("Music", "mjˈuːzɪk"), ("library", "lˈIbɹəɹiː")],
          "internet": [("Internet", "ˈɪntənˌɛt"), ("radio", "ɹˈAdiˈQːː")], "tv": [("T.V.", "tˌiːvˈiːː")]},
}


def spelled(lang, cid, text, end, oh=None, am=None):
    words = PHONEMES.get(lang, {}).get(cid)
    if not words:
        return text.rstrip(".") + end
    if am:  # try another way of saying "A.M." (--am)
        words = [(w, am) if w == "A.M." else (w, p) for w, p in words]
    if oh:  # try another ending for the "o" of radio (--oh)
        words = [(w, p[:p.index("di") + 2] + oh.replace("O", "Q" if lang == "b" else "O")) if w.lower() == "radio" else (w, p) for w, p in words]
    return " ".join(f"[{w}](/{p}/)" for w, p in words) + end


# The broadcast polish: rumble and hiss cut and gentle compression (TONE), then the clip brought to
# LOUDNESS by one fixed gain, measured first, with a limiter that only catches the peaks the gain
# raises. Every clip comes out equally loud, so the announcement volume means the same for each.
# (A loudness filter that adapts as it goes, loudnorm, hits its peak ceiling before its target on a
# clip of a second or two: short clips came out up to 6 dB apart.)
TONE = "highpass=f=110,lowpass=f=8000,acompressor=threshold=-20dB:ratio=3:attack=8:release=150"
LOUDNESS = -17.0  # LUFS
CEILING = 0.84    # the limiter's ceiling (linear): -1.5 dBFS
LEAD, TAIL = "adelay=120", "apad=pad_dur=0.25"  # a breath before each clip, a moment after


def measured_loudness(path, chain=TONE):
    """The integrated loudness (LUFS) of path through chain."""
    r = subprocess.run(["ffmpeg", "-hide_banner", "-nostats", "-i", path, "-af", chain + ",ebur128=framelog=quiet",
                        "-f", "null", "-"], capture_output=True, text=True, check=True)
    i = float(re.findall(r"^\s+I:\s+(-?[\d.]+) LUFS", r.stderr, re.M)[-1])
    if i < -50:
        raise SystemExit(f"{path}: too quiet to measure ({i} LUFS): is it silent?")
    return i


def level(loudness):
    """The fixed gain from a measured loudness to LOUDNESS, and the limiter for the peaks it raises."""
    return f"volume={LOUDNESS - loudness:.2f}dB,alimiter=limit={CEILING}:attack=5:release=50:level=false:latency=true"


def polish_filter(path):
    return f"{LEAD},{TONE},{level(measured_loudness(path))},{TAIL}"


def render(pipe, voice, text, wav, speed):
    import numpy as np, soundfile as sf
    audio, ph = [], []
    for _, p, a in pipe(text, voice=voice, speed=speed):
        audio.append(np.asarray(a)); ph.append(p)
    sf.write(wav, np.concatenate(audio), 24000)
    return " ".join(ph)


def encode(src, mp3):
    """Polish src (any audio ffmpeg reads) into the radio's clip format."""
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", src, "-af", polish_filter(src),
                    "-ac", "1", "-ar", "22050", "-b:a", "48k", mp3], check=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--voice", help="one voice, clips written straight into --out")
    ap.add_argument("--voices", help="comma-separated voices, one sub-folder each")
    ap.add_argument("--out", required=True)
    ap.add_argument("--speed", type=float, default=0.92)
    # Ending punctuation: without it the model clips the last vowel ("radi-"); a full stop or
    # an ellipsis makes it finish the word. --ends ".,..." renders one folder per ending to compare.
    ap.add_argument("--end", default=".")
    ap.add_argument("--oh", help="compare endings for radio's o, e.g. 'ˌO|ˌOː|ˈO'")
    ap.add_argument("--am", help="compare ways of saying A.M., e.g. 'ˌAˈɛm|ˈA ˈɛm'")
    ap.add_argument("--only", help="only these clip ids, e.g. am,fm")
    ap.add_argument("--plain", action="store_true", help="let the model guess the pronunciation")
    ap.add_argument("--wx", action="store_true", help="the weather alert clips (wx-…) only; without it they're skipped")
    ap.add_argument("--ends", help="compare endings, e.g. '.|...|!' (folders <voice>_<n>)")
    a = ap.parse_args()
    from kokoro import KPipeline
    voices = [a.voice] if a.voice else a.voices.split(",")
    ends = a.ends.split("|") if a.ends else [a.end]
    ohs = a.oh.split("|") if a.oh else [None]
    if a.oh: ends = ends * len(ohs)
    ams = a.am.split("|") if a.am else [None]
    if a.am: ends = ends * len(ams)
    pipes = {}
    with tempfile.TemporaryDirectory() as tmp:
        for v in voices:
          for n, end in enumerate(ends):
            oh = ohs[n] if a.oh else None
            am = ams[n] if a.am else None
            lang = v[0]  # a = American English, b = British English
            pipe = pipes.setdefault(lang, KPipeline(lang_code=lang))
            out = a.out if a.voice else os.path.join(a.out, v + (f"_{n}" if a.ends or a.oh or a.am else ""))
            os.makedirs(out, exist_ok=True)
            for cid, text in CLIPS:
                if a.only and cid not in a.only.split(","):
                    continue
                # Weather alerts only with --wx, and only them.
                if cid.startswith("wx-") != a.wx:
                    continue
                wav = os.path.join(tmp, f"{v}_{cid}.wav")
                ph = render(pipe, v, text if a.plain else spelled(lang, cid, text, end, oh, am), wav, a.speed)
                with open(os.path.join(a.out, "phonemes.txt"), "a") as log:
                    log.write(f"{os.path.basename(out)}\t{cid}\t{text}\t{ph}\n")
                encode(wav, os.path.join(out, cid + ".mp3"))
                print(v, cid, os.path.getsize(os.path.join(out, cid + ".mp3")), "bytes")


if __name__ == "__main__":
    main()
