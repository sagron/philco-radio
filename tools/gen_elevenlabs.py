#!/usr/bin/env python3
"""Announcer voices made with ElevenLabs, for the radio's downloads (Setup > Downloads).

Same phrases as tools/gen_announcements.py (one list, kept there), the same broadcast polish and
loudness, written as one folder per voice for tools/audio_packs.py:

  python3 tools/gen_elevenlabs.py voices                          # the voices your account can use
  python3 tools/gen_elevenlabs.py make --voice George --id el_george --name "George (British)" --out voices-src
  python3 tools/gen_elevenlabs.py make ... --wx                   # also its own weather-alert clips
  python3 tools/gen_elevenlabs.py design --description "A warm 1940s American radio announcer, \
      mid-Atlantic accent, smooth baritone" --out previews       # three previews to listen to
  python3 tools/gen_elevenlabs.py save --generated <id from a preview> --name "Announcer 1946"
  python3 tools/gen_elevenlabs.py polish --raw <folder of <clip>.mp3> --out voices-src/<id> --name "..."
                                                                  # clips made elsewhere (the app, the connector)
  python3 tools/gen_elevenlabs.py script --clips modes            # one take's text for a whole set...
  python3 tools/gen_elevenlabs.py split --take take.mp3 --clips modes --out raw/<id>   # ...cut into clips
  python3 tools/gen_elevenlabs.py script --clips numbers          # whole frequency readings, for the units...
  python3 tools/gen_elevenlabs.py units --take take.mp3 --words take.json --out data/announce/<voice>
                                                                  # ...cut out of them by the word timings
then  python3 tools/audio_packs.py build && python3 tools/audio_packs.py upload --to s3://<bucket>/audio ...

The API key is read from ELEVENLABS_API_KEY or a file (--key-file, default ~/.elevenlabs_key) that you
make yourself; it's never printed or written anywhere. Needs ffmpeg; nothing else beyond Python 3.

Licence: on ElevenLabs' free plan the audio is for non-commercial use only, and anything published must
credit ElevenLabs ("elevenlabs.io" in the title); paid plans include a commercial licence. With
--credit (on by default) the voice's name carries "elevenlabs.io", which covers the free plan's rule.
Check ElevenLabs' current terms before publishing.
"""
import argparse, base64, json, os, re, subprocess, sys, tempfile, time, urllib.error, urllib.parse, urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gen_announcements import CLIPS, FILTER, MODES  # the phrases and the polish: one place for both
import spoken_numbers as sn  # frequency readings: the radio's rules (lib/core/spoken_numbers.cpp)

API = 'https://api.elevenlabs.io'
DEFAULT_MODEL = 'eleven_v4'


def api_key(path):
    k = os.environ.get('ELEVENLABS_API_KEY', '').strip()
    if not k and path and os.path.exists(os.path.expanduser(path)):
        k = open(os.path.expanduser(path), encoding='utf-8').read().strip()
    if not k:
        sys.exit('No API key: set ELEVENLABS_API_KEY, or put the key alone in a file and pass --key-file <path>')
    return k


def call(key, method, path, body=None, accept='application/json', tries=5):
    data = json.dumps(body).encode() if body is not None else None
    for n in range(tries):
        req = urllib.request.Request(API + path, data=data, method=method, headers={
            'xi-api-key': key, 'Accept': accept, 'User-Agent': 'ShantymanVoices/1.0',
            **({'Content-Type': 'application/json'} if data else {})})
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                return r.read(), r.headers
        except urllib.error.HTTPError as e:
            msg = e.read().decode('utf-8', 'replace')[:400]
            if e.code in (409, 429, 500, 502, 503) and n < tries - 1:  # busy: wait and try again
                time.sleep(2 * (n + 1))
                continue
            sys.exit(f'ElevenLabs said {e.code}: {msg}')
        except urllib.error.URLError as e:
            if n < tries - 1:
                time.sleep(2 * (n + 1))
                continue
            sys.exit(f"Couldn't reach ElevenLabs: {e.reason}")


def all_voices(key):
    out, token = [], None
    while True:
        q = {'page_size': 100, **({'next_page_token': token} if token else {})}
        body, _ = call(key, 'GET', '/v2/voices?' + urllib.parse.urlencode(q))
        d = json.loads(body)
        out += d.get('voices', [])
        token = d.get('next_page_token')
        if not d.get('has_more') or not token:
            return out


def find_voice(key, want):
    vs = all_voices(key)
    for v in vs:
        if v['voice_id'] == want:
            return v
    w = want.lower()
    exact = [v for v in vs if v['name'].lower() == w or v['name'].lower().split(' - ')[0].strip() == w]
    if len(exact) == 1:
        return exact[0]
    near = [v for v in vs if v['name'].lower().startswith(w)]
    if len(near) == 1:
        return near[0]
    names = ', '.join(v['name'] for v in (exact or near or vs)[:15])
    sys.exit(f'"{want}" matches {len(exact or near)} voices. Use the voice id, or one of: {names}')


def polish(raw, mp3):
    subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-i', raw, '-af', FILTER,
                    '-ac', '1', '-ar', '22050', '-b:a', '48k', mp3], check=True)


def write_meta(out, name, about, credit):
    meta = {'name': f'{name} · elevenlabs.io' if credit else name,
            'about': about or 'Made with ElevenLabs (elevenlabs.io)'}
    with open(os.path.join(out, 'voice.json'), 'w', encoding='utf-8') as f:
        json.dump(meta, f, ensure_ascii=False, indent=1)


def clips_wanted(a):
    for cid, text in CLIPS:
        if a.only and cid not in a.only.split(','):
            continue
        if cid.startswith('wx-') and not a.wx:
            continue
        yield cid, text


# ---------------------------------------------------------------- commands
def cmd_voices(a):
    for v in sorted(all_voices(api_key(a.key_file)), key=lambda v: (v.get('category', ''), v['name'])):
        lab = v.get('labels') or {}
        bits = [lab.get(k) for k in ('accent', 'gender', 'age', 'description', 'use_case') if lab.get(k)]
        print(f"{v['voice_id']}  {v.get('category', ''):12} {v['name']}" + (f"  ({', '.join(bits)})" if bits else ''))


def cmd_make(a):
    key = api_key(a.key_file)
    v = find_voice(key, a.voice)
    want = list(clips_wanted(a))
    chars = sum(len(t) for _, t in want)
    print(f"{v['name']} ({v['voice_id']}): {len(want)} clips, {chars} characters with {a.model}")
    if a.dry_run:
        return
    out = os.path.join(a.out, a.id)
    os.makedirs(out, exist_ok=True)
    settings = {'stability': a.stability, 'similarity_boost': a.similarity, 'style': a.style,
                'use_speaker_boost': True, 'speed': a.speed}
    with tempfile.TemporaryDirectory() as tmp:
        for cid, text in want:
            body = {'text': text, 'model_id': a.model, 'voice_settings': settings, 'seed': a.seed}
            audio, hdr = call(key, 'POST', f"/v1/text-to-speech/{v['voice_id']}?output_format=mp3_44100_128", body,
                              accept='audio/mpeg')
            raw = os.path.join(tmp, cid + '.mp3')
            open(raw, 'wb').write(audio)
            polish(raw, os.path.join(out, cid + '.mp3'))
            print(f"  {cid}: {os.path.getsize(os.path.join(out, cid + '.mp3'))} bytes"
                  + (f" ({hdr.get('character-cost')} credits)" if hdr.get('character-cost') else ''))
    write_meta(out, a.name or v['name'].split(' - ')[0], a.about, a.credit)
    print(f'-> {out}')


def cmd_design(a):
    key = api_key(a.key_file)
    body = {'voice_description': a.description, 'model_id': a.model, 'auto_generate_text': not a.text,
            **({'text': a.text} if a.text else {})}
    res, _ = call(key, 'POST', '/v1/text-to-voice/design?output_format=mp3_44100_128', body)
    d = json.loads(res)
    os.makedirs(a.out, exist_ok=True)
    for i, p in enumerate(d.get('previews', []), 1):
        path = os.path.join(a.out, f"preview-{i}-{p['generated_voice_id']}.mp3")
        open(path, 'wb').write(base64.b64decode(p['audio_base_64']))
        print(f"  {path}  (keep it: save --generated {p['generated_voice_id']} --name ...)")
    with open(os.path.join(a.out, 'description.txt'), 'w', encoding='utf-8') as f:
        f.write(a.description + '\n')


def cmd_save(a):
    key = api_key(a.key_file)
    res, _ = call(key, 'POST', '/v1/text-to-voice', {
        'voice_name': a.name, 'voice_description': a.description or a.name, 'generated_voice_id': a.generated})
    print('Saved to your ElevenLabs voices as', json.loads(res).get('voice_id'), '- use it with make --voice <that id>')


def clip_set(name):
    """modes, events, wx, numbers, or a comma-separated list of clip ids, in the order they're spoken."""
    if name == 'numbers':  # whole readings that hold every unit (see units)
        return [(f'{b.lower()}{k}', sn.reading_text(sn.spoken_frequency(b, k))) for b, k in sn.carriers()]
    kind = lambda c: 'modes' if c in MODES else 'wx' if c.startswith('wx-') else 'events'
    if name in ('modes', 'events', 'wx'):
        return [(c, t) for c, t in CLIPS if kind(c) == name]
    texts = dict(CLIPS)
    return [(c, texts[c]) for c in name.split(',')]


def cmd_script(a):
    # One take for the whole set: the same voice and tone in every clip, one request (the free plan
    # limits requests a minute), and split splits it again. [pause] works on eleven_v3/eleven_v4.
    lines = [t if t[-1] in '.!?' else t + '.' for _, t in clip_set(a.clips)]
    print(f' {a.gap}\n'.join(lines))


def silences(path, floor_db, min_len):
    r = subprocess.run(['ffmpeg', '-hide_banner', '-nostats', '-i', path, '-af',
                        f'silencedetect=noise={floor_db}dB:d={min_len}', '-f', 'null', '-'],
                       capture_output=True, text=True, check=True)
    h, m, s = re.search(r'Duration: (\d+):(\d+):([\d.]+)', r.stderr).groups()
    dur = int(h) * 3600 + int(m) * 60 + float(s)
    starts = [float(x) for x in re.findall(r'silence_start: (-?[\d.]+)', r.stderr)]
    ends = [float(x) for x in re.findall(r'silence_end: ([\d.]+)', r.stderr)]
    ends += [dur] * (len(starts) - len(ends))  # a silence that runs to the end
    return dur, list(zip(starts, ends))


def cmd_split(a):
    want = clip_set(a.clips)
    dur, quiet = silences(a.take, a.floor, a.min_gap)
    lead = next((e for s, e in quiet if s <= 0.05), 0.0)
    tail = next((s for s, e in quiet if e >= dur - 0.05), dur)
    inner = [(s, e) for s, e in quiet if s > 0.05 and e < dur - 0.05]
    if len(inner) < len(want) - 1:
        sys.exit(f'{a.take}: only {len(inner)} gaps for {len(want)} clips; try a lower --min-gap or a higher --floor')
    # The breaks between clips are the longest gaps: the ones inside a phrase are much shorter.
    gaps = sorted(sorted(inner, key=lambda g: g[1] - g[0], reverse=True)[:len(want) - 1])
    edges = [lead] + [x for g in gaps for x in g] + [tail]
    os.makedirs(a.out, exist_ok=True)
    chars = sum(len(t) for _, t in want)
    for i, (cid, text) in enumerate(want):
        start, end = max(0.0, edges[2 * i] - 0.04), min(dur, edges[2 * i + 1] + 0.08)  # keep the breath in and the tail
        subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-i', a.take, '-ss', f'{start:.3f}', '-to', f'{end:.3f}',
                        '-ac', '1', os.path.join(a.out, cid + '.wav')], check=True)
        share = (end - start) / (tail - lead) * chars / len(text)  # near 1 when the cut matches the words
        print(f'  {cid:32} {start:6.2f}-{end:6.2f}s  {end - start:4.2f}s  {"" if 0.35 < share < 2.5 else "check: "}{text}')
    print(f'-> {a.out} (then polish --raw {a.out})')


def cmd_polish(a):
    os.makedirs(a.out, exist_ok=True)
    ids = {cid for cid, _ in CLIPS}
    for fn in sorted(os.listdir(a.raw)):
        cid, ext = os.path.splitext(fn)
        if ext.lower() in ('.mp3', '.wav') and cid in ids:
            polish(os.path.join(a.raw, fn), os.path.join(a.out, cid + '.mp3'))
            print('  ', cid)
    write_meta(a.out, a.name, a.about, a.credit)


# Frequency readings. The units (lib/core/spoken_numbers.h) are cut out of whole readings, never
# recorded alone, so each keeps the inflection of its place; the cuts are at the quietest point near
# where the take's word timings put each boundary, with a short fade so a join never clicks. The take
# gets the clips' polish as one piece (one loudness for every unit), and the units are 16-bit mono WAV
# so the radio can join them sample for sample.
UNIT_RATE = 16000  # the polish cuts everything above 8 kHz
SAMPLES = [('FM', 98700), ('FM', 101100), ('FM', 100300), ('FM', 88500), ('FM', 107900), ('FM', 96000),
           ('AM', 1440), ('AM', 700), ('AM', 1000), ('AM', 880), ('AM', 1010), ('SW', 9585), ('SW', 11735), ('SW', 15000)]


def unit_filter():
    """The clips' polish without its lead-in, tail or loudness step (done over the whole take)."""
    return ','.join(f for f in FILTER.split(',') if not f.startswith(('adelay', 'apad', 'loudnorm')))


def load_take(path):
    import numpy as np
    base = unit_filter()
    r = subprocess.run(['ffmpeg', '-hide_banner', '-nostats', '-i', path, '-af',
                        base + ',loudnorm=I=-15:TP=-1.5:LRA=7:print_format=json', '-f', 'null', '-'],
                       capture_output=True, text=True, check=True)
    m = json.loads(r.stderr[r.stderr.rindex('{'):r.stderr.rindex('}') + 1])
    ln = (f"loudnorm=I=-15:TP=-1.5:LRA=7:linear=true:measured_I={m['input_i']}:measured_TP={m['input_tp']}:"
          f"measured_LRA={m['input_lra']}:measured_thresh={m['input_thresh']}:offset={m['target_offset']}")
    raw = subprocess.run(['ffmpeg', '-loglevel', 'error', '-i', path, '-af', base + ',' + ln, '-ac', '1',
                          '-ar', str(UNIT_RATE), '-f', 's16le', '-'], capture_output=True, check=True).stdout
    return np.frombuffer(raw, dtype='<i2').astype(np.float32) / 32768


def take_words(path):
    """The take's words with their times (seconds), from the generation's results: a list of
    {text, start, end}, or an object holding one as "words". Tags such as [pause] are left out."""
    d = json.load(open(path, encoding='utf-8'))
    if isinstance(d, dict):
        d = d.get('words') or (d.get('alignment') or {}).get('words') or []
    return [w for w in d if w.get('type', 'word') == 'word' and not str(w.get('text', '')).startswith('[')]


def norm(t):
    return re.sub(r'[^a-z0-9-]', '', t.lower())


def energy_db(x, i0, i1, win):
    """Loudness (dB) of each win-sample window starting at i0..i1."""
    import numpy as np
    i0, i1 = max(i0, 0), max(min(i1, len(x) - win), 0)
    if i1 <= i0:
        return i0, np.array([-120.0])
    sq = np.concatenate([[0.0], np.cumsum(x.astype(np.float64) ** 2)])
    e = (sq[i0 + win:i1 + win] - sq[i0:i1]) / win
    return i0, 10 * np.log10(e + 1e-12)


def quietest(x, t, span=0.06):
    """The quietest moment within span of t (seconds): where to cut between two words."""
    win = int(0.01 * UNIT_RATE)
    i0, e = energy_db(x, int((t - span) * UNIT_RATE), int((t + span) * UNIT_RATE), win)
    return (i0 + int(e.argmin()) + win // 2) / UNIT_RATE


def edge(x, t, step, floor=-45.0, limit=0.25):
    """From t, the first moment (going back for an onset, step < 0; forward for an end, step > 0)
    that stays below floor dB for 30 ms."""
    win, hold = int(0.01 * UNIT_RATE), int(0.03 * UNIT_RATE)
    i = int(t * UNIT_RATE)
    stop = i + int(step * limit * UNIT_RATE)
    while (i > stop if step < 0 else i < stop):
        a, b = (i - hold, i) if step < 0 else (i, i + hold)
        _, e = energy_db(x, a, b, win)
        if e.max() < floor:
            return i / UNIT_RATE
        i += int(step * 0.005 * UNIT_RATE)
    return stop / UNIT_RATE


def faded(seg, fade_in, fade_out):
    import numpy as np
    seg = seg.copy()
    for n, sl, ramp in ((int(fade_in * UNIT_RATE), slice(0, None), 1), (int(fade_out * UNIT_RATE), slice(None, None, -1), -1)):
        n = min(n, len(seg) // 2)
        if n:
            w = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, n))
            if ramp > 0:
                seg[:n] *= w
            else:
                seg[-n:] *= w[::-1]
    return seg


def write_wav(path, seg):
    import numpy as np, wave
    with wave.open(path, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(UNIT_RATE)
        w.writeframes((np.clip(seg, -1, 1) * 32767).astype('<i2').tobytes())


def cmd_units(a):
    import numpy as np
    if len(a.take) != len(a.words):
        sys.exit('give a --words file for each --take')
    readings = [sn.spoken_frequency(b, k) for b, k in sn.carriers()]
    found = {}  # unit -> [samples], from every take
    for take, words_file in zip(a.take, a.words):
        x, words = load_take(take), take_words(words_file)
        want = [u for r in readings for u in r]
        if len(words) != len(want):
            sys.exit(f'{words_file}: {len(words)} words, but the numbers script has {len(want)}: was it made from script --clips numbers?')
        n = 0
        for ri, units in enumerate(readings):
            ws = words[n:n + len(units)]
            for u, w in zip(units, ws):
                if norm(w['text']) != norm(sn.unit_text(u)):
                    sys.exit(f'{words_file}: heard {w["text"]!r} where {sn.unit_text(u)!r} goes (reading {ri + 1})')
            n += len(units)
            nxt = float(words[n]['start']) if n < len(words) else len(x) / UNIT_RATE
            cuts = [edge(x, float(ws[0]['start']), -1) - 0.01]
            cuts += [quietest(x, (float(p['end']) + float(q['start'])) / 2) for p, q in zip(ws, ws[1:])]
            cuts.append(min(edge(x, float(ws[-1]['end']), 1) + 0.05, nxt))
            for i, u in enumerate(units):
                s0, s1 = int(cuts[i] * UNIT_RATE), int(cuts[i + 1] * UNIT_RATE)
                if s1 - s0 < int(0.04 * UNIT_RATE):
                    sys.exit(f'{take}: {u} in reading {ri + 1} came out {(s1 - s0) / UNIT_RATE:.3f} s long: check the word timings')
                found.setdefault(u, []).append(faded(x[s0:s1], 0.004, 0.004))
    missing = sorted(set(sn.all_units()) - set(found))
    if missing:
        sys.exit('not in the takes: ' + ' '.join(missing))
    os.makedirs(a.out, exist_ok=True)
    chosen = {}
    for u, segs in sorted(found.items()):  # the take whose length is most typical of this unit
        mid = float(np.median([len(s) for s in segs]))
        chosen[u] = min(segs, key=lambda s: abs(len(s) - mid))
        write_wav(os.path.join(a.out, u + '.wav'), chosen[u])
    size = sum(os.path.getsize(os.path.join(a.out, u + '.wav')) for u in chosen)
    print(f'{len(chosen)} units -> {a.out} ({size / 1000:,.0f} KB)')
    if a.preview:  # whole readings, joined as the radio joins them, to listen to
        os.makedirs(a.preview, exist_ok=True)
        for b, k in SAMPLES:
            units = sn.spoken_frequency(b, k)
            write_wav(os.path.join(a.preview, f'f-{b.lower()}-{k}.wav'), np.concatenate([chosen[u] for u in units]))
            print('  ', sn.reading_text(units))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--key-file', default='~/.elevenlabs_key')
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('voices', help='list the voices your account can use')
    m = sub.add_parser('make', help='render the clips in one voice')
    m.add_argument('--voice', required=True, help='a voice name or id (see voices)')
    m.add_argument('--id', required=True, help='the pack id: a-z, 0-9, _ and -, e.g. el_george')
    m.add_argument('--name', help='what the app shows (default: the voice name)')
    m.add_argument('--about', help='a line under the name in the app')
    m.add_argument('--out', required=True, help='the folder of voice folders (one is made for this voice)')
    m.add_argument('--wx', action='store_true', help="also the weather-alert clips (its own, instead of the default voice's)")
    m.add_argument('--only', help='only these clip ids, e.g. am,fm')
    m.add_argument('--model', default=DEFAULT_MODEL)
    m.add_argument('--stability', type=float, default=0.5)
    m.add_argument('--similarity', type=float, default=0.75)
    m.add_argument('--style', type=float, default=0.0)
    m.add_argument('--speed', type=float, default=1.0)
    m.add_argument('--seed', type=int, default=1946, help='the same seed gives (nearly) the same take again')
    m.add_argument('--dry-run', action='store_true', help='say what it would cost, render nothing')
    d = sub.add_parser('design', help='make three preview voices from a description')
    d.add_argument('--description', required=True)
    d.add_argument('--text', help='what the previews say (100-1000 characters); default: made up for you')
    d.add_argument('--model', default='eleven_ttv_v3')
    d.add_argument('--out', required=True)
    s = sub.add_parser('save', help='keep a designed preview as a voice on your account')
    s.add_argument('--generated', required=True)
    s.add_argument('--name', required=True)
    s.add_argument('--description')
    p = sub.add_parser('polish', help='polish clips made elsewhere and name the voice')
    p.add_argument('--raw', required=True)
    p.add_argument('--out', required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--about')
    sc = sub.add_parser('script', help='the text for one take of a whole set (the app, the connector)')
    sc.add_argument('--clips', default='modes', help='modes, events, wx, numbers, or clip ids, e.g. am,fm')
    sc.add_argument('--gap', default='[pause]', help='what goes between clips (default [pause], eleven_v3/v4)')
    sp = sub.add_parser('split', help='cut a take of the script text into one file per clip')
    sp.add_argument('--take', required=True, help='the take, e.g. an mp3 from the app or the connector')
    sp.add_argument('--clips', default='modes', help='the same set script was given')
    sp.add_argument('--out', required=True, help='a folder for <clip>.wav (then polish --raw it)')
    sp.add_argument('--floor', type=float, default=-40, help='quieter than this (dB) is a gap')
    sp.add_argument('--min-gap', type=float, default=0.12, help='shortest gap (seconds)')
    un = sub.add_parser('units', help='cut takes of script --clips numbers into frequency-reading units')
    un.add_argument('--take', action='append', required=True, help='a take (repeat for more: the most typical cut of each unit is kept)')
    un.add_argument('--words', action='append', required=True, help="that take's word timings (JSON), in the same order")
    un.add_argument('--out', required=True, help='the voice folder, e.g. data/announce/el_hostess40s')
    un.add_argument('--preview', help='also write sample readings here, joined as the radio joins them')
    for x in (m, p):
        x.add_argument('--no-credit', dest='credit', action='store_false', help='leave "elevenlabs.io" out of the name (paid plans)')
    a = ap.parse_args()
    {'voices': cmd_voices, 'make': cmd_make, 'design': cmd_design, 'save': cmd_save, 'polish': cmd_polish,
     'script': cmd_script, 'split': cmd_split, 'units': cmd_units}[a.cmd](a)


if __name__ == '__main__':
    main()
