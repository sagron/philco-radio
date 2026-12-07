#!/usr/bin/env python3
"""Shantyman audio library: the extra announcer voices a radio can download (Setup > Downloads).

Build the library, then publish it to any https site (port 443), the same place as the scene packs
for ours:

  python3 tools/audio_packs.py build                     # voices-src -> voices-library/audio
  python3 tools/audio_packs.py upload --to s3://shantyman-scapes/audio --profile r2 [--dry-run]

build: --voices (default voices-src) holds one sub-folder per voice, as tools/gen_announcements.py
--voices ... --out <folder> or tools/gen_elevenlabs.py make them: voices-src/af_sky/am.mp3, fm.mp3, ...
(give a voice its own weather clips, wx-*.mp3, or the radio uses its default voice's). A voice built
into the radio (a folder of the same name in data/announce) is left out. A voice.json in a voice's
folder names it:
  { "name": "Sky (American)", "about": "Bright and clear" }
(or pass --name af_sky="Sky (American)"; without either the folder name is used). It writes
index.json, and copies the clips to voices/<id>/<version>/ under --out (default voices-library/audio).
Each file is listed with its size and SHA-256, which the radio checks before keeping it. A pack's
version comes from its files, so a changed clip shows up on radios as an update, and lands at a new
address: a cached old clip can never be paired with a new catalog.

upload: checks every file the catalog lists against the build, then syncs the clips (cached for a
year: their addresses never change), then index.json (cached a minute), so a radio never sees a
catalog before its files are there. Needs the AWS CLI with a profile for the bucket. For Cloudflare R2:
make an R2 API token with Object Read & Write on the bucket only, run  aws configure --profile r2
yourself (region auto), and give --endpoint https://<account id>.r2.cloudflarestorage.com (or put
endpoint_url in that profile, or set AWS_ENDPOINT_URL). Old versions stay up, so a radio part-way
through an install isn't cut off; --prune removes what the new catalog no longer lists.

Radios use https://scapes.shantyman.app/audio/ by default (AUDIO_LIBRARY_URL in include/config.h);
for another host, set Setup > Downloads > Library address to the public address of --to.
"""
import argparse, hashlib, json, os, re, shutil, subprocess, sys

ID = re.compile(r'^[a-z0-9][a-z0-9_-]{0,31}$')
NAME = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$')
CLIP_EXT = ('.mp3', '.wav', '.ogg')
MAX_FILE = 16 << 20  # the radio's limit for one file
BUILT_IN = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'data', 'announce')


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 16), b''):
            h.update(b)
    return h.hexdigest()


def build(a):
    names = dict(n.split('=', 1) for n in a.name or [])
    out = os.path.abspath(a.out)
    shutil.rmtree(os.path.join(out, 'voices'), ignore_errors=True)  # only this build's versions
    packs = []
    for vid in sorted(os.listdir(a.voices)):
        src = os.path.join(a.voices, vid)
        if not os.path.isdir(src):
            continue
        if not ID.match(vid):
            sys.exit(f'{vid}: a voice folder name must be 1-32 of a-z, 0-9, _ and - (it becomes the id)')
        if os.path.isdir(os.path.join(BUILT_IN, vid)):
            print(f'  {vid}: built into the radio (data/announce), left out')
            continue
        meta = {}
        if os.path.exists(os.path.join(src, 'voice.json')):
            meta = json.load(open(os.path.join(src, 'voice.json'), encoding='utf-8'))
        clips = []
        for fn in sorted(os.listdir(src)):
            if not fn.lower().endswith(CLIP_EXT):
                continue
            if not NAME.match(fn):
                sys.exit(f'{vid}/{fn}: file names must be plain letters, digits, ".", "_" and "-"')
            p = os.path.join(src, fn)
            size = os.path.getsize(p)
            if not size or size > MAX_FILE:
                sys.exit(f'{vid}/{fn}: {size} bytes (empty, or over 16 MB)')
            clips.append((fn, p, size, sha256(p)))
        if not clips:
            print(f'  {vid}: no clips, skipped')
            continue
        version = hashlib.sha256(''.join(c[3] for c in clips).encode()).hexdigest()[:12]
        dest = os.path.join(out, 'voices', vid, version)
        os.makedirs(dest, exist_ok=True)
        files = []
        for fn, p, size, digest in clips:
            shutil.copyfile(p, os.path.join(dest, fn))
            files.append({'path': f'voices/{vid}/{version}/{fn}', 'bytes': size, 'sha256': digest})
        pack = {'id': vid, 'kind': 'voice', 'name': names.get(vid) or meta.get('name') or vid, 'version': version, 'files': files}
        if meta.get('about'):
            pack['about'] = meta['about']
        packs.append(pack)
        print(f'  {vid}: {len(files)} clips, {sum(f["bytes"] for f in files) / 1000:,.0f} KB')
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'index.json'), 'w', encoding='utf-8') as f:
        json.dump({'version': 1, 'packs': packs}, f, indent=1, ensure_ascii=False)
    print(f'{len(packs)} voices -> {out}/index.json')


def upload(a):
    site = os.path.abspath(a.site)
    index = os.path.join(site, 'index.json')
    if not os.path.isfile(index):
        sys.exit(f'No {index}: run build first')
    if not a.to.startswith('s3://') or a.to.rstrip('/') == 's3:/':
        sys.exit('--to needs a bucket and folder, e.g. s3://shantyman-scapes/audio')
    packs = json.load(open(index, encoding='utf-8')).get('packs', [])
    for p in packs:  # never publish a catalog that promises files the radio can't verify
        for f in p['files']:
            path = os.path.join(site, *f['path'].split('/'))
            if not os.path.isfile(path) or os.path.getsize(path) != f['bytes'] or sha256(path) != f['sha256']:
                sys.exit(f'{f["path"]}: missing or changed since the build; run build again')
    aws = shutil.which('aws')
    if not aws:
        sys.exit('The AWS CLI is needed for upload (https://aws.amazon.com/cli/)')
    dest = a.to.rstrip('/')
    opts = (['--endpoint-url', a.endpoint] if a.endpoint else []) + (['--profile', a.profile] if a.profile else []) + \
           (['--dryrun'] if a.dry_run else [])
    # The clips. Their folder is their version, so the same address always holds the same bytes: cache
    # them for good, and skip ones already there (--size-only: a rebuild only changes their times).
    sync = [aws, 's3', 'sync', site, dest, '--no-progress', '--exclude', 'index.json', '--size-only',
            '--cache-control', 'public, max-age=31536000, immutable'] + opts
    # 1. The clips first.
    subprocess.run(sync, check=True)
    # 2. The catalog, once everything it lists is up; a minute's cache, so updates show up soon.
    subprocess.run([aws, 's3', 'cp', index, dest + '/index.json', '--no-progress', '--content-type', 'application/json',
                    '--cache-control', 'public, max-age=60'] + opts, check=True)
    # 3. Optional: old versions. Only after the catalog moved on, and only under this folder.
    if a.prune:
        subprocess.run(sync + ['--delete'], check=True)  # same options: it uploads nothing new, only deletes
    print(('Would upload' if a.dry_run else 'Uploaded') + f' {len(packs)} voices to {dest}/. Radios find them in '
          'Setup > Downloads (Check the library) when their library address is its public address.')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build', help='make index.json and copy the clips')
    b.add_argument('--voices', default='voices-src', help='a folder with one sub-folder of clips per voice (default voices-src)')
    b.add_argument('--out', default=os.path.join('voices-library', 'audio'),
                   help='the library folder to write (default voices-library/audio)')
    b.add_argument('--name', action='append', help='id="Shown name" (repeatable)')
    u = sub.add_parser('upload', help='publish a built library to an S3 or R2 bucket')
    u.add_argument('--to', required=True, help='the bucket and folder, e.g. s3://shantyman-scapes/audio')
    u.add_argument('--site', default=os.path.join('voices-library', 'audio'),
                   help='the built library (default voices-library/audio)')
    u.add_argument('--endpoint', help='for R2: https://<account id>.r2.cloudflarestorage.com')
    u.add_argument('--profile', help='the AWS CLI profile with the bucket\'s key, e.g. r2')
    u.add_argument('--prune', action='store_true', help='then remove old versions the catalog no longer lists')
    u.add_argument('--dry-run', action='store_true', help='show what would change, upload nothing')
    a = ap.parse_args()
    {'build': build, 'upload': upload}[a.cmd](a)


if __name__ == '__main__':
    main()
