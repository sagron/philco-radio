#!/usr/bin/env python3
"""Turn a photo into a visualizer plate: 16:9 crop around a focus point, 1080p and 4K versions, and the
plate's JSON (positions converted to the cropped picture).

  tools/make-plate.py fireplace original.jpg --focus 0.5 0.55 --credit "Name, URL" --license CC0 \
      --firebox 0.31 0.48 0.38 0.36 [--out data/vis/plates]

Writes <id>-1080.jpg (1920x1080, ~q78) and, if the photo is big enough, <id>-4k.jpg (3840x2160), plus
<id>.json listing both, so the display picks the smallest one that is sharp on its screen. A photo too
small for 1920 wide is refused: the point of a plate is to look photographic.
"""
import argparse, json, os
from PIL import Image, ImageOps

ap = argparse.ArgumentParser()
ap.add_argument('id', choices=['fireplace', 'fireplace-xmas', 'xmas-tree', 'menorah'])
ap.add_argument('photo')
ap.add_argument('--out', default='data/vis/plates')
ap.add_argument('--focus', nargs=2, type=float, default=[0.5, 0.5], help='point to keep, as fractions of the photo')
ap.add_argument('--credit', required=True)
ap.add_argument('--license', required=True)
ap.add_argument('--firebox', nargs=4, type=float)
ap.add_argument('--fuel', type=float)
ap.add_argument('--lights-in', nargs=4, type=float)
ap.add_argument('--star', nargs=2, type=float)
ap.add_argument('--window', nargs=4, type=float)
ap.add_argument('--wicks', nargs=18, type=float, help='nine u v pairs, left to right')
ap.add_argument('--shamash', type=int)
ap.add_argument('--ambient', type=float)
ap.add_argument('--no-4k', action='store_true', help='skip the 4K version (to save space on the radio)')
a = ap.parse_args()

im = ImageOps.exif_transpose(Image.open(a.photo)).convert('RGB')
W, H = im.size
# largest 16:9 window that fits, centred on the focus point as far as the edges allow
cw, ch = (W, round(W * 9 / 16)) if W * 9 / 16 <= H else (round(H * 16 / 9), H)
cx = min(max(a.focus[0] * W - cw / 2, 0), W - cw)
cy = min(max(a.focus[1] * H - ch / 2, 0), H - ch)
if cw < 1920:
    raise SystemExit(f'{a.photo}: only {cw}x{ch} after a 16:9 crop; need at least 1920x1080')
crop = im.crop((round(cx), round(cy), round(cx + cw), round(cy + ch)))

def P(u, v):  # photo fraction -> crop fraction
    return [round((u * W - cx) / cw, 4), round((v * H - cy) / ch, 4)]
def R(r):
    (x, y), (x2, y2) = P(r[0], r[1]), P(r[0] + r[2], r[1] + r[3])
    return [x, y, round(x2 - x, 4), round(y2 - y, 4)]

os.makedirs(a.out, exist_ok=True)
images = {}
for width, tag, q in [(1920, '1080', 78), (3840, '4k', 74)]:
    if width == 3840 and (cw < 3840 or a.no_4k):
        continue
    name = f'{a.id}-{tag}.jpg'
    crop.resize((width, width * 9 // 16), Image.LANCZOS).save(os.path.join(a.out, name), quality=q, optimize=True, progressive=True)
    images[str(width)] = name
meta = {'images': images, 'credit': a.credit, 'license': a.license, 'focus': [0.5, 0.5]}
if a.firebox: meta['firebox'] = R(a.firebox)
if a.fuel is not None: meta['fuel'] = a.fuel
if a.lights_in: meta['lights'] = 'auto'; meta['lightsIn'] = R(a.lights_in)
if a.star: meta['star'] = P(*a.star)
if a.window: meta['window'] = R(a.window)
if a.wicks: meta['wicks'] = [P(a.wicks[i], a.wicks[i + 1]) for i in range(0, 18, 2)]
if a.shamash is not None: meta['shamash'] = a.shamash
if a.ambient is not None: meta['ambient'] = a.ambient
json.dump(meta, open(os.path.join(a.out, a.id + '.json'), 'w'), indent=2)
for n in list(images.values()) + [a.id + '.json']:
    print(f'{n}: {os.path.getsize(os.path.join(a.out, n)) // 1024} KB')
