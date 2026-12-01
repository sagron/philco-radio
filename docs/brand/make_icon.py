"""Shantyman icon: a ship's brass porthole whose glass is a radio dial.
Lantern glow behind the glass, a tuning needle, and a swell that doubles as a sound wave.
Writes shantyman.svg (on navy, for Alexa) and shantyman-clear.svg (transparent, for Google)."""
import math

NAVY, DEEP = "#0e1a24", "#08121a"
BRASS, BRASS_HI, BRASS_LO = "#b98a4b", "#e2b46e", "#7a5627"
AMBER, AMBER_HI = "#f2a541", "#f7c67a"
ROPE = "#e9dfc9"

C = 256  # 512 canvas


def porthole():
    out = []
    R = 210  # outer ring
    out.append(f'<circle cx="{C}" cy="{C}" r="{R}" fill="url(#brass)"/>')
    out.append(f'<circle cx="{C}" cy="{C}" r="{R}" fill="none" stroke="{BRASS_LO}" stroke-width="8"/>')
    for i in range(6):
        a = math.radians(i * 60 - 90)
        x, y = C + 178 * math.cos(a), C + 178 * math.sin(a)
        out.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="15" fill="{BRASS_LO}"/>')
        out.append(f'<circle cx="{x - 3:.1f}" cy="{y - 3:.1f}" r="10" fill="{BRASS_HI}"/>')
    for i in range(31):
        a = math.radians(-165 + i * 5)
        if any(abs(math.degrees(a) - (k * 60 - 90)) < 9 for k in range(6)): continue
        r1, r2 = 160, (172 if i % 5 == 0 else 166)
        out.append(f'<line x1="{C + r1 * math.cos(a):.1f}" y1="{C + r1 * math.sin(a):.1f}" x2="{C + r2 * math.cos(a):.1f}" y2="{C + r2 * math.sin(a):.1f}" stroke="{BRASS_LO}" stroke-width="{4 if i % 5 == 0 else 2.5}" stroke-linecap="round"/>')
    out.append(f'<circle cx="{C}" cy="{C}" r="150" fill="{BRASS_LO}"/>')
    out.append(f'<circle cx="{C}" cy="{C}" r="138" fill="url(#glass)"/>')
    out.append('<g clip-path="url(#inside)">')
    # the lantern moon, rising out of the sea
    out.append(f'<circle cx="{C}" cy="{C + 10}" r="135" fill="url(#lantern)"/>')
    out.append(f'<circle cx="{C}" cy="{C + 18}" r="62" fill="url(#moon)"/>')
    # the sea: its surface is a sound wave, with its echo below
    def wave(base, amp, cycles, phase=0.0):
        pts = []
        for k in range(0, 301, 3):
            t = k / 300
            env = 0.3 + 0.7 * math.sin(math.pi * t)
            pts.append((C - 150 + k, base + amp * env * math.sin(t * math.pi * cycles + phase)))
        return pts
    top = wave(C + 52, 22, 5)
    out.append(f'<path d="M{top[0][0]:.1f},{top[0][1]:.1f} ' + ' '.join(f'L{x:.1f},{y:.1f}' for x, y in top[1:]) + f' L{C + 150},{C + 160} L{C - 150},{C + 160} Z" fill="{NAVY}"/>')
    for pts, w, op in [(top, 11, 1), (wave(C + 92, 14, 5, 0.6), 7, .55), (wave(C + 122, 8, 5, 1.2), 5, .3)]:
        line = ' '.join(f'{x:.1f},{y:.1f}' for x, y in pts)
        out.append(f'<polyline points="{line}" fill="none" stroke="{ROPE}" stroke-width="{w}" stroke-linecap="round" stroke-linejoin="round" opacity="{op}"/>')
    out.append('</g>')
    # glass sheen
    out.append(f'<path d="M{C - 112},{C - 50} A124,124 0 0 1 {C - 40},{C - 118}" fill="none" stroke="#ffffff" stroke-opacity=".2" stroke-width="12" stroke-linecap="round"/>')
    return '\n'.join(out)


def defs():
    return f'''<defs>
  <radialGradient id="brass" cx="38%" cy="32%" r="75%">
    <stop offset="0" stop-color="{BRASS_HI}"/><stop offset=".55" stop-color="{BRASS}"/><stop offset="1" stop-color="{BRASS_LO}"/>
  </radialGradient>
  <radialGradient id="glass" cx="50%" cy="40%" r="65%">
    <stop offset="0" stop-color="#1c3346"/><stop offset="1" stop-color="{DEEP}"/>
  </radialGradient>
  <radialGradient id="lantern" cx="50%" cy="50%" r="50%">
    <stop offset="0" stop-color="{AMBER_HI}" stop-opacity=".95"/><stop offset=".45" stop-color="{AMBER}" stop-opacity=".55"/>
    <stop offset="1" stop-color="{AMBER}" stop-opacity="0"/>
  </radialGradient>
  <radialGradient id="bg" cx="50%" cy="45%" r="70%">
    <stop offset="0" stop-color="#16293a"/><stop offset="1" stop-color="{DEEP}"/>
  </radialGradient>
  <radialGradient id="moon" cx="40%" cy="35%" r="70%">
    <stop offset="0" stop-color="{AMBER_HI}"/><stop offset="1" stop-color="{AMBER}"/>
  </radialGradient>
  <clipPath id="inside"><circle cx="{C}" cy="{C}" r="138"/></clipPath>
</defs>'''


def svg(background):
    bg = f'<rect width="512" height="512" fill="url(#bg)"/>' if background else ''
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" width="512" height="512">\n{defs()}\n{bg}\n{porthole()}\n</svg>\n'


open('shantyman.svg', 'w').write(svg(True))
open('shantyman-clear.svg', 'w').write(svg(False))
