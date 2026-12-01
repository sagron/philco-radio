"""Shantyman icon, v2: a realistic brass porthole. Through the glass, a lantern moon over a swell;
a small boat rides the swell with a shantyman at the prow, singing, notes rising into the night.
Writes shantyman.svg (navy square, Alexa) and shantyman-clear.svg (transparent, Google)."""
import math

NAVY, DEEP = "#0e1a24", "#07101a"
AMBER, AMBER_HI = "#f2a541", "#ffd896"
ROPE = "#efe4cc"
SIL = "#05090e"     # silhouettes
C = 256
R_OUT, R_IN, R_GLASS = 214, 152, 136


def ring():
    o = []
    # cast shadow under the porthole
    o.append(f'<circle cx="{C + 6}" cy="{C + 10}" r="{R_OUT}" fill="#000" opacity=".45" filter="url(#soft)"/>')
    # hinge lug (left) and dog clamp (right) sit under the ring's edge
    o.append(f'<rect x="{C - R_OUT - 22}" y="{C - 30}" width="60" height="60" rx="14" fill="url(#brassLin)" stroke="#5e3f17" stroke-width="3"/>')
    o.append(f'<rect x="{C - R_OUT - 14}" y="{C - 8}" width="44" height="16" rx="8" fill="#5e3f17" opacity=".7"/>')
    o.append(f'<path d="M{C + R_OUT - 30},{C - 22} h46 a12,12 0 0 1 12,12 v20 a12,12 0 0 1 -12,12 h-46 z" fill="url(#brassLin)" stroke="#5e3f17" stroke-width="3"/>')
    o.append(f'<path d="M{C + R_OUT + 14},{C - 40} q16,40 0,80" fill="none" stroke="url(#brassLin)" stroke-width="14" stroke-linecap="round"/>')
    # the ring: base metal, a light sweep from the top left, turned grooves
    o.append(f'<circle cx="{C}" cy="{C}" r="{R_OUT}" fill="url(#brassRad)"/>')
    o.append(f'<circle cx="{C}" cy="{C}" r="{R_OUT}" fill="url(#sweep)"/>')
    o.append(f'<circle cx="{C}" cy="{C}" r="{R_OUT - 2}" fill="none" stroke="#fff3d0" stroke-opacity=".35" stroke-width="3"/>')
    o.append(f'<circle cx="{C}" cy="{C}" r="{R_OUT}" fill="none" stroke="#4a3010" stroke-width="5"/>')
    for r, col, op in [(200, "#5e3f17", .5), (198, "#fff1c8", .25), (166, "#5e3f17", .5), (164, "#fff1c8", .25)]:
        o.append(f'<circle cx="{C}" cy="{C}" r="{r}" fill="none" stroke="{col}" stroke-opacity="{op}" stroke-width="2"/>')
    # engraved tuning scale on the upper ring
    for i in range(41):
        deg = -160 + i * 3.5
        if any(abs(deg - b) < 7 for b in (-150, -90, -30)):
            continue
        a = math.radians(deg)
        big = i % 5 == 0
        r1, r2 = 172, (192 if big else 184)
        for dx, col, op in [(1.2, "#fff1c8", .35), (0, "#4a3010", .75)]:
            o.append(f'<line x1="{C + r1 * math.cos(a) + dx:.1f}" y1="{C + r1 * math.sin(a) + dx:.1f}" x2="{C + r2 * math.cos(a) + dx:.1f}" y2="{C + r2 * math.sin(a) + dx:.1f}" stroke="{col}" stroke-opacity="{op}" stroke-width="{3 if big else 2}" stroke-linecap="round"/>')
    # domed bolts with a specular glint
    for deg in (-150, -90, -30, 30, 90, 150):
        a = math.radians(deg)
        x, y = C + 183 * math.cos(a), C + 183 * math.sin(a)
        o.append(f'<circle cx="{x + 2:.1f}" cy="{y + 3:.1f}" r="15" fill="#2e1d08" opacity=".55"/>')
        o.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="14" fill="url(#bolt)"/>')
        o.append(f'<ellipse cx="{x - 4:.1f}" cy="{y - 5:.1f}" rx="5" ry="3.5" fill="#fffbe8" opacity=".75"/>')
    # inner bevel stepping down to a dark rubber gasket
    o.append(f'<circle cx="{C}" cy="{C}" r="{R_IN}" fill="url(#bevel)"/>')
    o.append(f'<circle cx="{C}" cy="{C}" r="{R_GLASS + 6}" fill="#111" />')
    return '\n'.join(o)


def wave(base, amp, cycles, phase=0.0, x0=-160, x1=160, step=3):
    pts = []
    for k in range(x0, x1 + 1, step):
        t = (k - x0) / (x1 - x0)
        pts.append((C + k, base + amp * math.sin(t * math.pi * cycles + phase)))
    return pts


def note(x, y, s, double=False):
    """An eighth note (or a pair of beamed eighths) with its head at (x, y), scale s."""
    if not double:
        return (f'<g transform="translate({x},{y}) scale({s}) rotate(-12)">'
                f'<ellipse cx="0" cy="0" rx="7" ry="5.2" fill="{ROPE}"/>'
                f'<rect x="5" y="-26" width="2.6" height="26" fill="{ROPE}"/>'
                f'<path d="M7.6,-26 q9,6 6,17 q-1,-8 -6,-10 z" fill="{ROPE}"/></g>')
    return (f'<g transform="translate({x},{y}) scale({s}) rotate(-12)">'
            f'<ellipse cx="0" cy="0" rx="7" ry="5.2" fill="{ROPE}"/><ellipse cx="20" cy="-4" rx="7" ry="5.2" fill="{ROPE}"/>'
            f'<rect x="5" y="-28" width="2.6" height="28" fill="{ROPE}"/><rect x="25" y="-32" width="2.6" height="28" fill="{ROPE}"/>'
            f'<path d="M5,-28 L27.6,-32 L27.6,-26 L5,-22 z" fill="{ROPE}"/></g>')


def scene():
    o = ['<g clip-path="url(#glassClip)">']
    o.append(f'<rect x="{C - 140}" y="{C - 140}" width="280" height="280" fill="url(#sky)"/>')
    # stars
    for x, y, r in [(-90, -80, 1.8), (-60, -105, 1.2), (70, -95, 1.6), (100, -60, 1.1), (-110, -30, 1.2), (40, -118, 1.0)]:
        o.append(f'<circle cx="{C + x}" cy="{C + y}" r="{r}" fill="#fff6dc" opacity=".8"/>')
    # lantern moon and its halo
    mx, my = C - 34, C + 2
    o.append(f'<circle cx="{mx}" cy="{my}" r="130" fill="url(#halo)"/>')
    o.append(f'<circle cx="{mx}" cy="{my}" r="62" fill="url(#moon)"/>')
    # far swell
    far = wave(C + 52, 7, 6, 0.4)
    o.append(f'<path d="M{far[0][0]},{far[0][1]:.1f} ' + ' '.join(f'L{x},{y:.1f}' for x, y in far[1:]) + f' L{C + 160},{C + 170} L{C - 160},{C + 170} Z" fill="#132637"/>')
    # moonpath glints
    for dy, w, op in [(60, 70, .55), (72, 52, .45), (84, 36, .35), (96, 22, .25)]:
        o.append(f'<rect x="{mx - w / 2}" y="{C + dy}" width="{w}" height="3.5" rx="1.75" fill="{AMBER_HI}" opacity="{op}"/>')
    # the boat: a dory riding the swell, bow to the left, against the moon
    bx, by = C - 4, C + 62
    o.append(f'<g transform="rotate(-6 {bx} {by})" fill="{SIL}">')
    # hull
    o.append(f'<path d="M{bx - 78},{by - 18} Q{bx - 60},{by + 4} {bx - 20},{by + 8} L{bx + 54},{by + 8} Q{bx + 70},{by + 2} {bx + 72},{by - 14} Z"/>')
    # mast, furled sail and stay
    o.append(f'<rect x="{bx + 26}" y="{by - 96}" width="4" height="84"/>')
    o.append(f'<path d="M{bx + 30},{by - 92} L{bx + 64},{by - 22} L{bx + 30},{by - 20} Z" opacity=".95"/>')
    o.append(f'<line x1="{bx + 28}" y1="{by - 96}" x2="{bx - 74}" y2="{by - 18}" stroke="{SIL}" stroke-width="1.8"/>')
    # the shantyman at the prow: one boot on the bow, arm flung up, singing
    px, py = bx - 52, by - 16
    o.append(f'<circle cx="{px + 4}" cy="{py - 47}" r="7"/>')                                  # head
    o.append(f'<path d="M{px - 4},{py - 54} l16,0 l-2,-5 l-12,0 z"/>')                         # cap
    o.append(f'<path d="M{px - 2},{py - 40} q6,-3 12,0 l2,24 l-15,0 z"/>')                      # coat
    o.append(f'<path d="M{px + 9},{py - 37} q14,-10 18,-26" fill="none" stroke="{SIL}" stroke-width="4.5" stroke-linecap="round"/>')  # raised arm
    o.append(f'<path d="M{px - 1},{py - 36} q-8,8 -6,18" fill="none" stroke="{SIL}" stroke-width="4" stroke-linecap="round"/>')      # other arm on the stay
    o.append(f'<path d="M{px},{py - 17} l-6,15 M{px + 9},{py - 17} l8,13" stroke="{SIL}" stroke-width="5" stroke-linecap="round"/>')  # legs
    o.append('</g>')
    # near swell over the hull's waterline, its crest a cream line (the sound wave)
    near = wave(C + 74, 9, 4, 1.1)
    o.append(f'<path d="M{near[0][0]},{near[0][1]:.1f} ' + ' '.join(f'L{x},{y:.1f}' for x, y in near[1:]) + f' L{C + 160},{C + 170} L{C - 160},{C + 170} Z" fill="url(#sea)"/>')
    o.append('<polyline points="' + ' '.join(f'{x},{y:.1f}' for x, y in near) + f'" fill="none" stroke="{ROPE}" stroke-width="5" stroke-linecap="round" opacity=".85"/>')
    deep = wave(C + 104, 6, 4, 2.0)
    o.append('<polyline points="' + ' '.join(f'{x},{y:.1f}' for x, y in deep) + f'" fill="none" stroke="{ROPE}" stroke-width="3" opacity=".35"/>')
    # notes rising from the singer into the sky
    o.append(note(C - 22, C - 44, 1.1))
    o.append(note(C + 12, C - 82, 1.0, double=True))
    o.append(note(C + 66, C - 52, 0.85))
    o.append('</g>')
    # glass: tint, curved highlight, a second faint reflection
    o.append(f'<circle cx="{C}" cy="{C}" r="{R_GLASS}" fill="url(#glassTint)"/>')
    o.append(f'<path d="M{C - 112},{C - 30} A118,118 0 0 1 {C - 30},{C - 114}" fill="none" stroke="#fff" stroke-opacity=".28" stroke-width="10" stroke-linecap="round"/>')
    o.append(f'<path d="M{C + 70},{C + 96} A118,118 0 0 0 {C + 104},{C + 60}" fill="none" stroke="#fff" stroke-opacity=".12" stroke-width="6" stroke-linecap="round"/>')
    o.append(f'<circle cx="{C}" cy="{C}" r="{R_GLASS}" fill="none" stroke="#000" stroke-opacity=".6" stroke-width="6"/>')
    return '\n'.join(o)


DEFS = f'''<defs>
  <filter id="soft" x="-20%" y="-20%" width="140%" height="140%"><feGaussianBlur stdDeviation="9"/></filter>
  <radialGradient id="bg" cx="50%" cy="42%" r="72%"><stop offset="0" stop-color="#18304a"/><stop offset="1" stop-color="{DEEP}"/></radialGradient>
  <radialGradient id="brassRad" cx="50%" cy="50%" r="50%">
    <stop offset=".70" stop-color="#9c6e33"/><stop offset=".82" stop-color="#d7a65e"/><stop offset=".92" stop-color="#a9783b"/><stop offset="1" stop-color="#6b4a1e"/>
  </radialGradient>
  <linearGradient id="sweep" x1="0" y1="0" x2="1" y2="1">
    <stop offset="0" stop-color="#fff2c4" stop-opacity=".55"/><stop offset=".35" stop-color="#fff2c4" stop-opacity=".08"/>
    <stop offset=".65" stop-color="#3a2408" stop-opacity=".05"/><stop offset="1" stop-color="#3a2408" stop-opacity=".5"/>
  </linearGradient>
  <linearGradient id="brassLin" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#e5b874"/><stop offset=".5" stop-color="#a87a3d"/><stop offset="1" stop-color="#6a4a1e"/></linearGradient>
  <radialGradient id="bolt" cx="38%" cy="32%" r="70%"><stop offset="0" stop-color="#f6d394"/><stop offset=".6" stop-color="#b3843f"/><stop offset="1" stop-color="#5b3c14"/></radialGradient>
  <linearGradient id="bevel" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#4b300f"/><stop offset=".5" stop-color="#8c6229"/><stop offset="1" stop-color="#f0c886"/></linearGradient>
  <linearGradient id="sky" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#0b1826"/><stop offset=".6" stop-color="#1d3550"/><stop offset="1" stop-color="#28405a"/></linearGradient>
  <radialGradient id="halo" cx="50%" cy="50%" r="50%"><stop offset=".35" stop-color="{AMBER}" stop-opacity=".55"/><stop offset="1" stop-color="{AMBER}" stop-opacity="0"/></radialGradient>
  <radialGradient id="moon" cx="42%" cy="38%" r="70%"><stop offset="0" stop-color="{AMBER_HI}"/><stop offset=".7" stop-color="{AMBER}"/><stop offset="1" stop-color="#d9832a"/></radialGradient>
  <linearGradient id="sea" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#0f2232"/><stop offset="1" stop-color="{DEEP}"/></linearGradient>
  <radialGradient id="glassTint" cx="35%" cy="30%" r="80%"><stop offset="0" stop-color="#bfe3ff" stop-opacity=".06"/><stop offset="1" stop-color="#000" stop-opacity=".12"/></radialGradient>
  <clipPath id="glassClip"><circle cx="{C}" cy="{C}" r="{R_GLASS}"/></clipPath>
</defs>'''


def svg(background):
    bg = '<rect width="512" height="512" fill="url(#bg)"/>' if background else ''
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" width="512" height="512">\n{DEFS}\n{bg}\n{ring()}\n{scene()}\n</svg>\n'


open('shantyman.svg', 'w').write(svg(True))
open('shantyman-clear.svg', 'w').write(svg(False))
