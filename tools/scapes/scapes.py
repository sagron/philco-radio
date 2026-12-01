#!/usr/bin/env python3
"""Shantyman Scapes: download the scene footage, make seamless 1080p/4K loops, and publish the packs.

Run it on a computer (Mac, Windows or Linux) with Python 3.9+ and ffmpeg installed:

  python3 tools/scapes/scapes.py fetch            # download the sources in sources.json (resumes; big files)
  python3 tools/scapes/scapes.py build            # cut steady shots, loop them, encode, write index.json
  python3 tools/scapes/scapes.py contact <id>     # a contact sheet of a source, to choose segments by hand
  python3 tools/scapes/scapes.py upload --to s3://BUCKET/scapes [--endpoint https://<acct>.r2.cloudflarestorage.com]
  python3 tools/scapes/scapes.py zip              # one zip of the finished site, to upload some other way
  python3 tools/scapes/scapes.py all              # fetch + build

Options: --only <pack or source id> (repeatable), --work <dir> (default ./scapes-work), --no-4k,
--codec h264|vp9 (h264 = .mp4, what tablets decode in hardware; vp9 = .webm).

Downloads go to <work>/raw/<source id>/; if a page can't be read automatically, the script says so:
download the video yourself into that folder and run build. Photos for the still scenes (fireplace,
tree, menorah) go to <work>/photos/; send those to be marked up (tools/make-plate.py).
Nothing here needs an account except upload (the AWS CLI, configured for the bucket).
"""
import argparse, html, json, os, re, shutil, subprocess, sys, time, urllib.parse, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
UA = 'ShantymanScapes/1.0 (home radio project; scene downloader)'
VIDEO_EXT = ('.mp4', '.mov', '.m4v', '.webm', '.mkv', '.ogv', '.mxf')
OK_LICENSES = ('public domain', 'cc0', 'cc by 2.0', 'cc by 3.0', 'cc by 4.0')

def log(*a):
    print(*a, flush=True)

def need_tools():
    for t in ('ffmpeg', 'ffprobe'):
        if not shutil.which(t):
            sys.exit(f'{t} not found. Install ffmpeg (macOS: brew install ffmpeg · Windows: winget install ffmpeg · Linux: apt install ffmpeg)')

def http(url, method='GET', headers=None):
    req = urllib.request.Request(url, method=method, headers={'User-Agent': UA, **(headers or {})})
    return urllib.request.urlopen(req, timeout=60)

def download(url, dest):
    """Resumable download with a progress line."""
    part = dest + '.part'
    have = os.path.getsize(part) if os.path.exists(part) else 0
    if os.path.exists(dest):
        log(f'  have {os.path.basename(dest)}'); return dest
    try:
        r = http(url, headers={'Range': f'bytes={have}-'} if have else {})
    except urllib.error.HTTPError as e:
        if e.code == 416: os.replace(part, dest); return dest
        raise
    if have and r.status != 206: have = 0  # server ignored the range: start over
    total = int(r.headers.get('Content-Length') or 0) + have
    with open(part, 'ab' if have else 'wb') as f:
        got, t0 = have, time.time()
        while True:
            b = r.read(1 << 20)
            if not b: break
            f.write(b); got += len(b)
            if total: print(f'\r  {os.path.basename(dest)[:50]}: {got / total:5.1%} of {total / 1e6:,.0f} MB', end='', flush=True)
    print()
    os.replace(part, dest)
    return dest

def safe_name(s):
    return re.sub(r'[^A-Za-z0-9._-]+', '_', s)[:120]

# ---------------------------------------------------------------- finding the files
def commons_url(name):
    return 'https://commons.wikimedia.org/wiki/Special:FilePath/' + urllib.parse.quote(name.replace(' ', '_'))

def archive_files(item):
    meta = json.load(http(f'https://archive.org/metadata/{urllib.parse.quote(item)}'))
    vids = [f for f in meta.get('files', []) if f['name'].lower().endswith(VIDEO_EXT)]
    vids.sort(key=lambda f: int(f.get('size') or 0), reverse=True)
    if not vids: raise RuntimeError(f'no video files in archive.org item {item}')
    f = vids[0]
    return [(f'https://archive.org/download/{urllib.parse.quote(item)}/{urllib.parse.quote(f["name"])}', f['name'])]

def page_files(page, match=None, max_files=1):
    """Video links on a web page (NPS B-roll pages, NPGallery assets), largest first."""
    text = http(page).read().decode('utf-8', 'replace')
    found = {}
    for m in re.finditer(r'''(?:href|src|data-src|data-video-src|content)\s*=\s*["']([^"']+)["']''', text, re.I):
        u = html.unescape(m.group(1))
        low = u.lower().split('?')[0]
        if not (low.endswith(VIDEO_EXT) or '/getasset/' in low or 'nps-audiovideo' in low): continue
        absu = urllib.parse.urljoin(page, u)
        ctx = re.sub(r'<[^>]+>', ' ', text[max(0, m.start() - 600): m.end() + 600]).lower()
        if match and match.lower() not in absu.lower() and match.lower() not in ctx: continue
        found.setdefault(absu, ctx)
    sized = []
    for u in found:
        try:
            r = http(u, method='HEAD')
            ctype, size = r.headers.get('Content-Type', ''), int(r.headers.get('Content-Length') or 0)
            if 'video' in ctype or u.lower().split('?')[0].endswith(VIDEO_EXT) or 'octet' in ctype:
                sized.append((size, u, r.headers.get('Content-Disposition', '')))
        except Exception:
            pass
    sized.sort(reverse=True)
    out = []
    for size, u, disp in sized[:max_files]:
        m = re.search(r'filename="?([^";]+)', disp)
        name = m.group(1) if m else os.path.basename(urllib.parse.urlparse(u).path) or 'video'
        if not name.lower().endswith(VIDEO_EXT): name += '.mp4'
        out.append((u, name))
    return out

def licence_ok(src):
    lic = src.get('license', '').lower()
    if not any(lic.startswith(x) for x in OK_LICENSES):
        sys.exit(f'{src["id"]}: licence "{src.get("license")}" is not allowed (public domain, CC0 or CC BY only)')
    if 'check' in lic:
        log(f'  NOTE {src["id"]}: licence marked "check": confirm it on the source page before publishing')

def fetch(cfg, work, only):
    os.makedirs(os.path.join(work, 'raw'), exist_ok=True)
    problems = []
    for pack in cfg['packs']:
        for src in pack['sources']:
            if only and pack['id'] not in only and src['id'] not in only: continue
            licence_ok(src)
            d = os.path.join(work, 'raw', src['id']); os.makedirs(d, exist_ok=True)
            log(f'{pack["id"]}/{src["id"]}')
            try:
                if 'commons' in src: files = [(commons_url(src['commons']), src['commons'])]
                elif 'archive' in src: files = archive_files(src['archive'])
                elif 'url' in src: files = [(src['url'], os.path.basename(urllib.parse.urlparse(src['url']).path))]
                else: files = page_files(src['page'], src.get('match'), src.get('max_files', 1))
                if not files: raise RuntimeError('no video links found on the page')
                for u, name in files: download(u, os.path.join(d, safe_name(name)))
            except Exception as e:
                where = src.get('page') or src.get('url') or src.get('commons') or src.get('archive')
                problems.append(f'{src["id"]}: {e}\n    download it by hand from {where}\n    into {d}')
    for ph in cfg.get('photos', []):
        if only and ph['plate'] not in only: continue
        d = os.path.join(work, 'photos', ph['plate']); os.makedirs(d, exist_ok=True)
        log(f'photo for {ph["plate"]}: {ph["commons"]}')
        try:
            download(commons_url(ph['commons']), os.path.join(d, safe_name(ph['commons'])))
            with open(os.path.join(d, 'CREDITS.txt'), 'a') as f: f.write(f'{ph["commons"]}: {ph["credit"]} ({ph["license"]})\n')
        except Exception as e:
            problems.append(f'photo {ph["commons"]}: {e}')
    if problems:
        log('\nSome sources need a hand:\n  ' + '\n  '.join(problems))
    log(f'\nDone. Raw files are in {os.path.join(work, "raw")}; photos in {os.path.join(work, "photos")}.')

# ---------------------------------------------------------------- cutting and looping
def probe(path):
    out = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
                          'stream=width,height,r_frame_rate:format=duration', '-of', 'json', path], capture_output=True, text=True)
    j = json.loads(out.stdout or '{}')
    s = (j.get('streams') or [{}])[0]
    n, d = (s.get('r_frame_rate') or '30/1').split('/')
    return {'w': int(s.get('width') or 0), 'h': int(s.get('height') or 0), 'fps': float(n) / float(d or 1),
            'dur': float((j.get('format') or {}).get('duration') or 0)}

def shots(path, dur):
    """Steady shots between cuts (ffmpeg scene detection on a small copy), longest first."""
    out = subprocess.run(['ffmpeg', '-hide_banner', '-nostats', '-i', path, '-an', '-vf',
                          "scale=320:-2,select='gt(scene,0.32)',showinfo", '-f', 'null', '-'], capture_output=True, text=True)
    cuts = [float(x) for x in re.findall(r'pts_time:([0-9.]+)', out.stderr)]
    head, tail = min(8, dur * 0.04), min(15, dur * 0.06)  # skip titles and end credits
    edges = [head] + [c for c in cuts if head < c < dur - tail] + [dur - tail]
    spans = [(a + 0.6, b - 0.6) for a, b in zip(edges, edges[1:]) if b - a > 1.5]
    return sorted(spans, key=lambda s: s[1] - s[0], reverse=True)

def encode(path, start, length, out, width, codec, fps):
    """One seamless loop: the shot's end cross-fades into its start."""
    c = round(min(1.5, length / 4), 2)
    h = width * 9 // 16
    vf = (f"[0:v]fps={fps},scale={width}:{h}:force_original_aspect_ratio=increase:flags=lanczos,crop={width}:{h},setsar=1,format=yuv420p,split[a][b];"
          f"[a]trim=start={c},setpts=PTS-STARTPTS[m];[b]trim=end={c},setpts=PTS-STARTPTS[h];"
          f"[m][h]xfade=transition=fade:duration={c}:offset={round(length - 2 * c, 3)}[v]")
    if codec == 'vp9':
        enc = ['-c:v', 'libvpx-vp9', '-crf', '31' if width <= 1920 else '33', '-b:v', '0', '-row-mt', '1', '-deadline', 'good', '-cpu-used', '2']
    else:
        enc = ['-c:v', 'libx264', '-preset', 'slow', '-profile:v', 'high', '-pix_fmt', 'yuv420p', '-movflags', '+faststart',
               *(['-crf', '20', '-maxrate', '9M', '-bufsize', '18M', '-level', '4.1'] if width <= 1920 else ['-crf', '22', '-maxrate', '24M', '-bufsize', '48M', '-level', '5.1'])]
    tmp = out + '.tmp' + os.path.splitext(out)[1]
    subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-ss', f'{start:.3f}', '-t', f'{length:.3f}', '-i', path,
                    '-filter_complex', vf, '-map', '[v]', '-an', *enc, tmp], check=True)
    os.replace(tmp, out)
    return round(length - c, 3)

def poster(video, out):
    subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-ss', '1', '-i', video, '-frames:v', '1', '-vf', 'scale=640:-2', '-q:v', '4', out], check=True)

def build(cfg, work, only, no4k, codec):
    site = os.path.join(work, 'site', 'scapes'); os.makedirs(site, exist_ok=True)
    idx_path = os.path.join(site, 'index.json')
    index = json.load(open(idx_path)) if os.path.exists(idx_path) else {'version': 1, 'packs': []}
    ext = '.webm' if codec == 'vp9' else '.mp4'
    for pack in cfg['packs']:
        if only and pack['id'] not in only and not any(s['id'] in only for s in pack['sources']): continue
        entry = next((p for p in index['packs'] if p['id'] == pack['id']), None)
        if not entry: entry = {'id': pack['id'], 'name': pack['name'], 'scenes': []}; index['packs'].append(entry)
        entry['name'] = pack['name']
        os.makedirs(os.path.join(site, pack['id']), exist_ok=True)
        for src in pack['sources']:
            if only and pack['id'] not in only and src['id'] not in only: continue
            licence_ok(src)
            d = os.path.join(work, 'raw', src['id'])
            files = sorted(f for f in (os.listdir(d) if os.path.isdir(d) else []) if f.lower().endswith(VIDEO_EXT))
            if not files: log(f'{src["id"]}: nothing in {d} (run fetch, or put the video there)'); continue
            entry['scenes'] = [s for s in entry['scenes'] if not s['id'].startswith(src['id'] + '-')]
            n = 0
            for f in files:
                path = os.path.join(d, f); info = probe(path)
                if info['w'] < 1280: log(f'  skip {f}: only {info["w"]}x{info["h"]}'); continue
                if 'segments' in src: picks = [(s, min(l, 30)) for s, l in src['segments']]
                else:
                    sp = [s for s in shots(path, info['dur']) if s[1] - s[0] >= 8] or shots(path, info['dur'])[:1]
                    picks = [((a + b) / 2 - min(b - a, 24) / 2, min(b - a, 24)) for a, b in sp[: src.get('shots', 1)]]
                fps = info['fps'] if info['fps'] <= 31 else info['fps'] / 2
                for start, length in picks:
                    if length < 4: continue
                    n += 1; sid = f'{src["id"]}-{n}'
                    log(f'  {pack["id"]}/{sid}: {start:.1f}s +{length:.1f}s from {f} ({info["w"]}x{info["h"]})')
                    videos, sizes, loop = {}, {}, None
                    for width, tag in ((1920, '1080'), (3840, '4k')):
                        if width == 3840 and (no4k or info['h'] < 2000): continue
                        rel = f'{pack["id"]}/{sid}-{tag}{ext}'
                        loop = encode(path, start, length, os.path.join(site, rel), width, codec, round(fps, 3))
                        videos[str(width)] = rel; sizes[str(width)] = os.path.getsize(os.path.join(site, rel))
                    poster(os.path.join(site, videos['1920']), os.path.join(site, f'{pack["id"]}/{sid}.jpg'))
                    entry['scenes'].append({'id': sid, 'title': src.get('title', ''), 'credit': src.get('credit', ''), 'license': src.get('license', ''),
                                            'loop': loop, 'poster': f'{pack["id"]}/{sid}.jpg', 'videos': videos, 'bytes': sizes})
    index['packs'] = [p for p in index['packs'] if p['scenes']]
    index['updated'] = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())
    json.dump(index, open(idx_path, 'w'), indent=1)
    credits = [f'{s["id"]}: {s["title"]}. {s["credit"]} ({s["license"]})' for p in index['packs'] for s in p['scenes']]
    open(os.path.join(site, 'CREDITS.txt'), 'w').write('\n'.join(credits) + '\n')
    total = sum(sum(s['bytes'].values()) for p in index['packs'] for s in p['scenes'])
    log(f'\nBuilt {sum(len(p["scenes"]) for p in index["packs"])} scenes in {len(index["packs"])} packs, {total / 1e6:,.0f} MB, in {site}')

def contact(work, sid):
    d = os.path.join(work, 'raw', sid)
    for f in sorted(os.listdir(d)):
        if not f.lower().endswith(VIDEO_EXT): continue
        info = probe(os.path.join(d, f)); step = max(2, info['dur'] / 40)
        out = os.path.join(d, os.path.splitext(f)[0] + '-contact.jpg')
        subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-i', os.path.join(d, f), '-vf',
                        f"fps=1/{step:.2f},scale=320:-2,drawtext=text='%{{pts\\:hms}}':x=6:y=6:fontcolor=white:box=1:boxcolor=black@0.5,tile=5x8",
                        '-frames:v', '1', out], check=True)
        log(f'{out}  (one frame every {step:.0f} s; use "segments": [[start, seconds], ...] in sources.json)')

LIMIT_GB = 9

def upload(work, dest, endpoint, profile, dry, force=False):
    site = os.path.join(work, 'site', 'scapes')
    if not shutil.which('aws'): sys.exit('The AWS CLI is needed for upload (https://aws.amazon.com/cli/), or use "zip" and upload the zip yourself')
    total = sum(os.path.getsize(os.path.join(dp, f)) for dp, _, fs in os.walk(site) for f in fs)
    if total > LIMIT_GB * 1e9 and not force:  # R2's free tier is 10 GB stored; stay under it
        sys.exit(f'The site is {total / 1e9:.1f} GB, over the {LIMIT_GB} GB safety limit (R2 free tier: 10 GB). Use --no-4k, fewer packs, or --force.')
    base = ['aws', 's3', 'sync', site, dest.rstrip('/'), '--no-progress'] + (['--endpoint-url', endpoint] if endpoint else []) + (['--profile', profile] if profile else []) + (['--dryrun'] if dry else [])
    subprocess.run(base + ['--exclude', 'index.json', '--exclude', '*.txt', '--cache-control', 'public, max-age=31536000, immutable'], check=True)
    subprocess.run(base + ['--exclude', '*', '--include', 'index.json', '--include', '*.txt', '--cache-control', 'public, max-age=300'], check=True)
    log(f'Uploaded. Set the display\'s Settings › Scenes › Scene library to the public address of {dest}')

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cmd', choices=['fetch', 'build', 'all', 'contact', 'upload', 'zip'])
    ap.add_argument('id', nargs='?')
    ap.add_argument('--work', default='scapes-work')
    ap.add_argument('--sources', default=os.path.join(HERE, 'sources.json'))
    ap.add_argument('--only', action='append', default=[])
    ap.add_argument('--no-4k', action='store_true')
    ap.add_argument('--codec', choices=['h264', 'vp9'], default='h264')
    ap.add_argument('--to'); ap.add_argument('--endpoint'); ap.add_argument('--profile'); ap.add_argument('--dry-run', action='store_true'); ap.add_argument('--force', action='store_true')
    a = ap.parse_args()
    cfg = json.load(open(a.sources)); only = set(a.only)
    if a.cmd in ('build', 'all', 'contact'): need_tools()
    if a.cmd in ('fetch', 'all'): fetch(cfg, a.work, only)
    if a.cmd in ('build', 'all'): build(cfg, a.work, only, a.no_4k, a.codec)
    if a.cmd == 'contact':
        if not a.id: sys.exit('contact needs a source id')
        contact(a.work, a.id)
    if a.cmd == 'upload':
        if not a.to: sys.exit('upload needs --to s3://bucket/prefix')
        upload(a.work, a.to, a.endpoint, a.profile, a.dry_run, a.force)
    if a.cmd == 'zip':
        z = shutil.make_archive(os.path.join(a.work, 'shantyman-scapes'), 'zip', os.path.join(a.work, 'site'))
        log(f'{z} ({os.path.getsize(z) / 1e6:,.0f} MB)')

if __name__ == '__main__':
    main()
