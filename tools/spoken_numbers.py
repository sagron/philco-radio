#!/usr/bin/env python3
"""Reading a frequency out like a broadcaster, from recorded units: the same rules as
lib/core/spoken_numbers.cpp, which the radio uses (host-tested there). Run this file to check the
two agree on the examples and the unit count.

The units are cut out of whole readings (carriers), never recorded alone, so each keeps the
inflection of its place: first, mid, or last before the band tag. carriers() picks a few frequencies
whose readings hold every unit the radio's bands need; tools/gen_elevenlabs.py turns them into one
take's script (script --clips numbers) and cuts the take into units (units).
"""

BANDS = {'AM': (550, 1700, 10), 'SW': (9300, 15500, 5), 'FM': (88000, 108000, 100)}  # lib/core/bands.h
TAGS = {'tag-am': 'A.M.', 'tag-fm': 'F.M.', 'tag-mhz': 'megahertz'}
ONES = ['', 'one', 'two', 'three', 'four', 'five', 'six', 'seven', 'eight', 'nine']
TEENS = ['ten', 'eleven', 'twelve', 'thirteen', 'fourteen', 'fifteen', 'sixteen', 'seventeen', 'eighteen', 'nineteen']
TENS = ['', '', 'twenty', 'thirty', 'forty', 'fifty', 'sixty', 'seventy', 'eighty', 'ninety']


def number_word(n):
    """1..99 as said: 'ninety-eight' (one word, so the take's word timings give it one span)."""
    if n < 10:
        return ONES[n]
    if n < 20:
        return TEENS[n - 10]
    return TENS[n // 10] + ('-' + ONES[n % 10] if n % 10 else '')


def _second_pair(w, r):  # 'forty' (1440), 'oh five' (1005), 'hundred' (1500)
    if r == 0:
        w.append('hundred')
    elif r < 10:
        w += ['oh', str(r)]
    else:
        w.append(str(r))


def spoken_frequency(band, khz):
    lo, hi, _ = BANDS[band]
    khz = min(max(khz, lo), hi)
    w = []
    if band == 'FM':
        tenths = (khz + 50) // 100
        mhz, frac = divmod(tenths, 10)
        if mhz < 100:
            w.append(str(mhz))
        elif mhz == 100:
            w += ['1', 'hundred']
        else:
            w.append('1')
            _second_pair(w, mhz - 100)
        if frac:
            w += ['point', str(frac)]
    elif band == 'AM':
        if khz == 1000:
            w += ['1', 'thousand']
        else:
            w.append(str(khz // 100))
            _second_pair(w, khz % 100)
    else:  # SW
        mhz, rest = divmod(khz, 1000)
        w.append(str(mhz))
        if rest:
            w.append('point')
            w += ['oh' if d == '0' else d for d in f'{rest:03d}'.rstrip('0')]
    out = [('last-' if i == len(w) - 1 else 'first-' if i == 0 else 'mid-') + x for i, x in enumerate(w)]
    return out + [{'FM': 'tag-fm', 'AM': 'tag-am', 'SW': 'tag-mhz'}[band]]


def unit_text(unit):
    if unit in TAGS:
        return TAGS[unit]
    word = unit.split('-', 1)[1]
    return number_word(int(word)) if word.isdigit() else word


def reading_text(units):
    t = ' '.join(unit_text(u) for u in units)
    t = t[0].upper() + t[1:]
    return t if t.endswith('.') else t + '.'


def frequencies():
    for band, (lo, hi, step) in BANDS.items():
        for khz in range(lo, hi + 1, step):
            yield band, khz


def all_units():
    return sorted({u for b, k in frequencies() for u in spoken_frequency(b, k)})


def carriers():
    """Frequencies whose readings hold every unit at least once, few of them: greedy, the most new
    units first, then the shortest reading."""
    need, picked = set(all_units()), []
    cands = [(b, k, spoken_frequency(b, k)) for b, k in frequencies()]
    while need:
        b, k, units = max(cands, key=lambda c: (len(need & set(c[2])), -len(reading_text(c[2]))))
        picked.append((b, k))
        need -= set(units)
    return picked


if __name__ == '__main__':
    j = lambda b, k: ' '.join(spoken_frequency(b, k))
    assert j('FM', 98700) == 'first-98 mid-point last-7 tag-fm'
    assert j('FM', 101100) == 'first-1 mid-oh mid-1 mid-point last-1 tag-fm'
    assert j('FM', 100300) == 'first-1 mid-hundred mid-point last-3 tag-fm'
    assert j('FM', 98000) == 'last-98 tag-fm'
    assert j('AM', 1440) == 'first-14 last-40 tag-am'
    assert j('AM', 700) == 'first-7 last-hundred tag-am'
    assert j('AM', 1000) == 'first-1 last-thousand tag-am'
    assert j('SW', 9585) == 'first-9 mid-point mid-5 mid-8 last-5 tag-mhz'
    assert j('SW', 10005) == 'first-10 mid-point mid-oh mid-oh last-5 tag-mhz'
    assert j('SW', 15000) == 'last-15 tag-mhz'
    assert reading_text(spoken_frequency('FM', 98700)) == 'Ninety-eight point seven F.M.'
    assert reading_text(spoken_frequency('SW', 9585)) == 'Nine point five eight five megahertz.'
    units = all_units()
    print(len(units), 'units;', len(carriers()), 'readings hold them all')
    for b, k in carriers():
        print(' ', reading_text(spoken_frequency(b, k)))
