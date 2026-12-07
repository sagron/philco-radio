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
    """modes, events, wx, or a comma-separated list of clip ids, in the order they're spoken."""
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
    sc.add_argument('--clips', default='modes', help='modes, events, wx, or clip ids, e.g. am,fm')
    sc.add_argument('--gap', default='[pause]', help='what goes between clips (default [pause], eleven_v3/v4)')
    sp = sub.add_parser('split', help='cut a take of the script text into one file per clip')
    sp.add_argument('--take', required=True, help='the take, e.g. an mp3 from the app or the connector')
    sp.add_argument('--clips', default='modes', help='the same set script was given')
    sp.add_argument('--out', required=True, help='a folder for <clip>.wav (then polish --raw it)')
    sp.add_argument('--floor', type=float, default=-40, help='quieter than this (dB) is a gap')
    sp.add_argument('--min-gap', type=float, default=0.12, help='shortest gap (seconds)')
    for x in (m, p):
        x.add_argument('--no-credit', dest='credit', action='store_false', help='leave "elevenlabs.io" out of the name (paid plans)')
    a = ap.parse_args()
    {'voices': cmd_voices, 'make': cmd_make, 'design': cmd_design, 'save': cmd_save, 'polish': cmd_polish,
     'script': cmd_script, 'split': cmd_split}[a.cmd](a)


if __name__ == '__main__':
    main()
