set -e
python3 make_icon.py
rsvg-convert -w 1024 -h 1024 shantyman-clear.svg -o clear-1024.png
rsvg-convert -w 1024 -h 1024 shantyman.svg -o navy-1024.png
python3 - <<'PY'
from PIL import Image
src = Image.open('clear-1024.png').convert('RGBA')
box = src.getbbox(); art = src.crop(box)          # the porthole, lugs and shadow, nothing around it
def padded(size, pad):
    inner = size - 2 * pad
    a = art.copy(); a.thumbnail((inner, inner), Image.LANCZOS)
    out = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    out.paste(a, ((size - a.width) // 2, (size - a.height) // 2), a)
    return out
padded(512, 56).save('alexa-512.png')     # transparent, Amazon suggests generous padding
padded(108, 10).save('alexa-108.png')
padded(144, 6).save('shantyman.png')      # Google: 144 px transparent, named for the project id
padded(48, 2).save('a48.png')
Image.open('navy-1024.png').resize((512, 512), Image.LANCZOS).save('alexa-512-navy.png')
Image.open('navy-1024.png').resize((108, 108), Image.LANCZOS).save('alexa-108-navy.png')
# preview on a checkerboard so the transparency shows
def checker(w, h, s=12):
    c = Image.new('RGBA', (w, h), (235, 235, 235, 255))
    for y in range(0, h, s):
        for x in range(0, w, s):
            if (x // s + y // s) % 2: c.paste((205, 205, 205, 255), (x, y, x + s, y + s))
    return c
W = 512 + 20 + 108 + 20 + 144 + 20 + 48
p = checker(W, 512)
for img, x in [(Image.open('alexa-512.png'), 0), (Image.open('alexa-108.png'), 532), (Image.open('shantyman.png'), 660), (Image.open('a48.png'), 824)]:
    p.paste(img, (x, 0), img)
p.convert('RGB').save('preview.png')
PY
