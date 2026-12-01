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


def ring(lugs=True):
    o = []
    # cast shadow under the porthole
    if lugs:  # the clamp, hinge and shadow (left off the small mark)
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


def bow():
    """Close in on a square-rigger's bow from the side (the ship runs off to the right, past the
    glass): stem, bulwark, bowsprit, the foremast with its course and topsail, stays."""
    o = [f'<g fill="{SIL}" stroke="{SIL}" stroke-linejoin="round">']
    # hull: stem rising to the bow, sheer falling aft, waterline at 344
    o.append('<path d="M206,298 Q212,326 232,346 L420,346 L420,318 Q320,312 222,302 Z" stroke-width="1"/>')
    # cutwater and figurehead knee
    o.append('<path d="M206,298 Q198,306 200,318 Q206,312 214,306 Z" stroke-width="1"/>')
    # bowsprit and jib-boom, tapering out over the water
    o.append('<path d="M214,299 L140,268 L139,271 L212,305 Z" stroke-width="1"/>')
    # bulwark rail and stanchions along the forecastle
    o.append('<path d="M222,302 Q320,311 420,317" fill="none" stroke-width="2.5"/>')
    # the foremast, its yards and sails (only their lower parts fit in the glass)
    o.append('<rect x="304" y="100" width="6" height="214" stroke-width="0"/>')
    o.append('<path d="M252,252 L392,252 L392,256 L252,256 Z" stroke-width="0"/>')                    # fore yard
    o.append('<path d="M258,256 L384,256 Q388,282 380,300 Q318,291 264,298 Q256,280 258,256 Z" stroke-width="1"/>')  # course
    o.append('<path d="M260,168 L372,168 L372,172 L260,172 Z" stroke-width="0"/>')                    # topsail yard
    o.append('<path d="M266,172 L366,172 Q370,206 364,238 Q316,230 272,236 Q264,206 266,172 Z" stroke-width="1"/>')  # topsail
    o.append('</g>')
    # rigging lines: fore stays to the bowsprit, a bobstay under it
    for x1, y1, x2, y2, w in [(142, 269, 306, 112, 1.6), (176, 283, 306, 150, 1.4), (150, 272, 206, 322, 1.4)]:
        o.append(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="{SIL}" stroke-width="{w}"/>')
    return '\n'.join(o)


def shantyman(x, y, s=1.0):
    """The shantyman in a captain's stance on the forecastle deck: one boot up on the bow, a hand
    on that knee, the other fist raised to lead the song. Tricorn, long coat, breeches, boots.
    Standing foot at (x, y), behind the bulwark; 62 units tall (eight heads)."""
    S = SIL
    g = f'<g transform="translate({x},{y}) scale({s})" fill="{S}" stroke="{S}" stroke-linecap="round" stroke-linejoin="round">'
    # standing leg (its foot hidden behind the bulwark)
    g += '<path d="M0.2,-23 L4,-23 Q5.2,-14 4.6,-9 L4.4,0 L1.6,0 L1.4,-9 Q0.2,-15 0.2,-23 Z" stroke-width="0.6"/>'
    # raised leg: thigh forward, knee bent, boot planted on the bow
    # one solid shape: thigh up to the knee, shin down to the boot (no strokes, so no seams)
    g += '<path d="M2,-21 L-1,-27.6 Q-7,-32.6 -12.8,-34 Q-15.6,-33.4 -15.8,-30.4 Q-16.8,-24.6 -18,-19 L-14.2,-18.6 C-13.2,-21.6 -11.4,-24.4 -11.8,-28.2 Q-6.6,-25.4 -1,-19.4 Z" stroke-width="0.6"/>'
    g += '<path d="M-19,-22 L-14,-22.6 L-14.6,-15.2 L-21.6,-13.6 L-21.6,-15.6 L-18,-16.6 Z" stroke-width="0.8"/>'  # boot, toe forward
    # torso and long coat, leaning a little toward the bow; the front skirt rides over the raised thigh
    # the front skirt is pushed up by the raised thigh and drapes over it, its hem hanging just past
    # the knee; the back skirt falls straight behind the standing leg
    g += '<path d="M-8.4,-49 C-9,-44 -7.6,-39 -7,-35.4 Q-10.4,-35.6 -14,-35.2 Q-14.8,-31.6 -13.4,-26.8 C-11.6,-22.4 -7,-19.6 -3,-19.4 Q0.2,-19.2 3,-19.6 L9.8,-18.2 L5.4,-34 C6.2,-38 8,-44 7.6,-49.5 Q-0.4,-52.6 -8.4,-49 Z" stroke-width="0.8"/>'
    # neck and head, tricorn, queue
    g += '<path d="M-2.2,-50 L1.2,-50 L0.8,-53.5 L-2,-53.5 Z" stroke-width="0.6"/>'
    g += '<ellipse cx="-0.8" cy="-57" rx="3.4" ry="4.1" stroke-width="0"/>'
    g += '<path d="M2.2,-56 Q3.8,-53.4 2.2,-51.6" fill="none" stroke-width="1.6"/>'
    g += '<path d="M-8.4,-59.2 L-10.6,-63.6 Q-6.2,-61.4 -3.6,-62.6 Q-0.8,-66.4 2,-62.6 Q4.6,-61.4 9,-63.6 L6.8,-59.2 Q-0.8,-61 -8.4,-59.2 Z" stroke-width="0.8"/>'
    # near arm: hand resting on the raised knee
    g += '<path d="M-7,-48 Q-11.5,-42 -12.6,-35.4" fill="none" stroke-width="3"/>'
    g += '<ellipse cx="-12.8" cy="-34.4" rx="2.2" ry="2" stroke-width="0"/>'
    # far arm: fist raised to lead the song
    g += '<path d="M6,-48.5 Q9.5,-56 9,-62" fill="none" stroke-width="3.1"/>'
    g += '<path d="M9,-62 Q8.8,-67 7.2,-71" fill="none" stroke-width="2.6"/>'
    g += '<ellipse cx="6.8" cy="-72.2" rx="1.8" ry="2.1" stroke-width="0"/>'
    # cutlass hanging at his hip, behind
    g += '<path d="M5.6,-33 Q9,-24 8,-15" fill="none" stroke-width="1.3"/>'
    return g + '</g>'


def scene():
    o = ['<g clip-path="url(#glassClip)">']
    o.append(f'<rect x="{C - 140}" y="{C - 140}" width="280" height="280" fill="url(#sky)"/>')
    for x, y, r in [(-90, -86, 1.8), (-58, -112, 1.2), (-116, -40, 1.2), (-30, -122, 1.0), (-104, -70, 0.9)]:
        o.append(f'<circle cx="{C + x}" cy="{C + y}" r="{r}" fill="#fff6dc" opacity=".8"/>')
    # lantern moon low over the horizon, behind the bow
    mx, my = 222, 246
    o.append(f'<circle cx="{mx}" cy="{my}" r="128" fill="url(#halo)"/>')
    o.append(f'<circle cx="{mx}" cy="{my}" r="60" fill="url(#moon)"/>')
    # the sea from the horizon down, the moon's path on it
    hz = 300
    o.append(f'<rect x="{C - 150}" y="{hz}" width="300" height="120" fill="url(#sea)"/>')
    o.append(f'<rect x="{C - 150}" y="{hz - 1}" width="300" height="2" fill="#2c4660" opacity=".8"/>')
    for dy, w, op in [(5, 58, .55), (12, 42, .45), (19, 28, .35), (26, 16, .25)]:
        o.append(f'<rect x="{mx - w / 2}" y="{hz + dy}" width="{w}" height="3" rx="1.5" fill="{AMBER_HI}" opacity="{op}"/>')
    # the ship's bow, and the shantyman standing at it, leading the song
    o.append(bow())
    o.append(shantyman(232, 314, 1.0))
    # near swell along the waterline: dark water in front, its crest the cream sound wave
    near = wave(342, 5, 4, 1.1)
    o.append(f'<path d="M{near[0][0]},{near[0][1]:.1f} ' + ' '.join(f'L{x},{y:.1f}' for x, y in near[1:])
             + f' L{C + 160},{C + 170} L{C - 160},{C + 170} Z" fill="url(#seaNear)"/>')
    o.append('<polyline points="' + ' '.join(f'{x},{y:.1f}' for x, y in near) + f'" fill="none" stroke="{ROPE}" stroke-width="5" stroke-linecap="round" opacity=".9"/>')
    deep = wave(368, 4, 4, 2.0)
    o.append('<polyline points="' + ' '.join(f'{x},{y:.1f}' for x, y in deep) + f'" fill="none" stroke="{ROPE}" stroke-width="3" opacity=".35"/>')
    # notes rising from the singer, drifting off to the open sky on the left
    o.append(note(208, 214, 0.9))
    o.append(note(176, 184, 0.85, double=True))
    o.append(note(150, 222, 0.7))
    o.append('</g>')
    o.append(f'<circle cx="{C}" cy="{C}" r="{R_GLASS}" fill="url(#glassTint)"/>')
    o.append(f'<path d="M{C + 30},{C - 114} A118,118 0 0 1 {C + 112},{C - 30}" fill="none" stroke="#fff" stroke-opacity=".22" stroke-width="10" stroke-linecap="round"/>')
    o.append(f'<path d="M{C - 104},{C + 60} A118,118 0 0 0 {C - 70},{C + 96}" fill="none" stroke="#fff" stroke-opacity=".10" stroke-width="6" stroke-linecap="round"/>')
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
  <linearGradient id="sea" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#14283a"/><stop offset="1" stop-color="#0a1724"/></linearGradient>
  <linearGradient id="seaNear" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#0b1825"/><stop offset="1" stop-color="{DEEP}"/></linearGradient>
  <radialGradient id="glassTint" cx="35%" cy="30%" r="80%"><stop offset="0" stop-color="#bfe3ff" stop-opacity=".06"/><stop offset="1" stop-color="#000" stop-opacity=".12"/></radialGradient>
  <clipPath id="glassClip"><circle cx="{C}" cy="{C}" r="{R_GLASS}"/></clipPath>
</defs>'''


def svg(background, lugs=True):
    bg = '<rect width="512" height="512" fill="url(#bg)"/>' if background else ''
    vb = '0 0 512 512' if lugs else f'{C - R_OUT - 4} {C - R_OUT - 4} {2 * R_OUT + 8} {2 * R_OUT + 8}'
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{vb}" width="512" height="512">\n{DEFS}\n{bg}\n{ring(lugs)}\n{scene()}\n</svg>\n'


open('shantyman.svg', 'w').write(svg(True))
open('shantyman-clear.svg', 'w').write(svg(False))
open('shantyman-mark.svg', 'w').write(svg(False, lugs=False))
