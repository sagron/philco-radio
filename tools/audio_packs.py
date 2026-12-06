#!/usr/bin/env python3
"""Shantyman audio library: the extra announcer voices a radio can download (Setup > Downloads).

Builds a folder to put on any https site (port 443), the same place as the scene packs for ours:

  python3 tools/audio_packs.py build --voices <folder> --out <site>/audio

<folder> holds one sub-folder per voice, as tools/gen_announcements.py --voices ... --out <folder>
makes them: <folder>/af_sky/am.mp3, fm.mp3, ... (add --wx there to give a voice its own weather
clips; without them the radio uses the shared set). A voice.json in a voice's folder names it:
  { "name": "Sky (American)", "about": "Bright and clear" }
(or pass --name af_sky="Sky (American)"; without either the folder name is used).

Writes <site>/audio/index.json and copies the clips to <site>/audio/voices/<id>/. Each file is listed
with its size and SHA-256, which the radio checks before keeping it; a pack's version is worked out
from its files, so a changed clip shows up on radios as an update. Then upload <site>/audio, e.g.
  aws s3 sync <site>/audio s3://BUCKET/audio --endpoint-url https://<account>.r2.cloudflarestorage.com
and point radios at https://<your site>/audio/ (the default is in include/config.h, AUDIO_LIBRARY_URL).
"""
import argparse, hashlib, json, os, re, shutil, sys

ID = re.compile(r'^[a-z0-9][a-z0-9_-]{0,31}$')
NAME = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$')
CLIP_EXT = ('.mp3', '.wav', '.ogg')
MAX_FILE = 16 << 20  # the radio's limit for one file


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 16), b''):
            h.update(b)
    return h.hexdigest()


def build(a):
    names = dict(n.split('=', 1) for n in a.name or [])
    out = os.path.abspath(a.out)
    packs = []
    for vid in sorted(os.listdir(a.voices)):
        src = os.path.join(a.voices, vid)
        if not os.path.isdir(src):
            continue
        if not ID.match(vid):
            sys.exit(f'{vid}: a voice folder name must be 1-32 of a-z, 0-9, _ and - (it becomes the id)')
        meta = {}
        if os.path.exists(os.path.join(src, 'voice.json')):
            meta = json.load(open(os.path.join(src, 'voice.json'), encoding='utf-8'))
        files, dest = [], os.path.join(out, 'voices', vid)
        os.makedirs(dest, exist_ok=True)
        for fn in sorted(os.listdir(src)):
            if not fn.lower().endswith(CLIP_EXT):
                continue
            if not NAME.match(fn):
                sys.exit(f'{vid}/{fn}: file names must be plain letters, digits, ".", "_" and "-"')
            p = os.path.join(src, fn)
            size = os.path.getsize(p)
            if not size or size > MAX_FILE:
                sys.exit(f'{vid}/{fn}: {size} bytes (empty, or over 16 MB)')
            shutil.copyfile(p, os.path.join(dest, fn))
            files.append({'path': f'voices/{vid}/{fn}', 'bytes': size, 'sha256': sha256(p)})
        if not files:
            print(f'  {vid}: no clips, skipped')
            continue
        version = hashlib.sha256(''.join(f['sha256'] for f in files).encode()).hexdigest()[:12]
        pack = {'id': vid, 'kind': 'voice', 'name': names.get(vid) or meta.get('name') or vid, 'version': version, 'files': files}
        if meta.get('about'):
            pack['about'] = meta['about']
        packs.append(pack)
        print(f'  {vid}: {len(files)} clips, {sum(f["bytes"] for f in files) / 1000:,.0f} KB')
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'index.json'), 'w', encoding='utf-8') as f:
        json.dump({'version': 1, 'packs': packs}, f, indent=1, ensure_ascii=False)
    print(f'{len(packs)} voices -> {out}/index.json')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build', help='make index.json and copy the clips')
    b.add_argument('--voices', required=True, help='a folder with one sub-folder of clips per voice')
    b.add_argument('--out', required=True, help='the library folder to write (e.g. site/audio)')
    b.add_argument('--name', action='append', help='id="Shown name" (repeatable)')
    a = ap.parse_args()
    if a.cmd == 'build':
        build(a)


if __name__ == '__main__':
    main()
