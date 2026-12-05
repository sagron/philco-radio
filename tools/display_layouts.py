"""Open every overlay of the display demo at common screen sizes and report what doesn't fit.

python3 -I tools/display_layouts.py <dir with index.html> <out dir> [only-viewport-name]

The dir holds data/display.html as index.html with `window.SHANTYMAN_DEMO = true` (and
`window.SHANTYMAN_APP_URL = 'app.html'`, data/index.html copied as app.html) plus the scripts it
loads from data/. Needs Python Playwright with Chromium. Prints each overlay that runs off screen,
each label cut off in the header, and any page wider than the screen; "all fit" when clean.
"""
import functools, http.server, json, os, sys, threading

from playwright.sync_api import sync_playwright

ROOT, OUT = sys.argv[1], sys.argv[2]
ONLY = sys.argv[3] if len(sys.argv) > 3 else None
os.makedirs(OUT, exist_ok=True)

VIEWPORTS = [  # name, width, height, scale, touch
    ("phone-small", 360, 740, 3, True),
    ("phone", 393, 852, 3, True),
    ("phone-large", 430, 932, 3, True),
    ("phone-landscape", 852, 393, 3, True),
    ("tablet-portrait", 768, 1024, 2, True),
    ("tablet-landscape", 1024, 768, 2, True),
    ("ipad-pro-landscape", 1366, 1024, 2, True),
    ("laptop", 1366, 768, 1, False),
    ("desktop", 1920, 1080, 1, False),
    ("wall-portrait", 1080, 1920, 1, True),
    ("wall-4k", 3840, 2160, 1, True),
]

# name, JS that opens it, selector of what must fit, JS that closes it
OVERLAYS = [
    ("source menu", "document.querySelector('#srcChip').click()", "#srcMenu", "document.querySelector('#srcChip').click()"),
    ("volume", "document.querySelector('#bVol').click()", "#volPop", "document.querySelector('#bVol').click()"),
    ("moods", "document.querySelector('#bMood').click()", "#moodPop", "document.querySelector('#bMood').click()"),
    ("holiday", "(b => { if (b) { if (!b.classList.contains('on')) b.click(); setTimeout(() => b.click(), 200); } })(document.querySelector('#holiCtl button'))", "#moodPop",
     "document.querySelector('#moodPop').classList.remove('open')"),
    ("profile menu", "document.querySelector('#bWho').click()", "#whoMenu", "document.querySelector('#bWho').click()"),
    ("guest QR", "document.querySelector('#bShare').click()", "#share .box", "document.querySelector('#share').classList.remove('open')"),
    ("settings", "document.querySelector('#bGear').click()", "#set .sheet", "document.querySelector('#set').classList.remove('open')"),
    ("place", "document.querySelector('#placeBar').click()", "#plc .sheet", "document.querySelector('#plc').classList.remove('open')"),
    ("stations", "document.querySelector('#tileBrowse').click()", None, "document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape'}))"),
]

MEASURE = """sel => {
  const W = document.documentElement.clientWidth, H = innerHeight, out = {pageWide: document.documentElement.scrollWidth - W};
  const vis = e => { const s = getComputedStyle(e); const r = e.getBoundingClientRect(); return s.display !== 'none' && s.visibility !== 'hidden' && r.width > 0 && r.height > 0; };
  if (sel) {
    const e = document.querySelector(sel);
    if (!e || !vis(e)) return {...out, missing: true};
    const r = e.getBoundingClientRect();
    out.box = [Math.round(r.left), Math.round(r.top), Math.round(r.right), Math.round(r.bottom)];
    out.off = {left: Math.max(0, Math.round(-r.left)), right: Math.max(0, Math.round(r.right - W)), top: Math.max(0, Math.round(-r.top)), bottom: Math.max(0, Math.round(r.bottom - H))};
  }
  // anything else poking past the sides (not fixed full-screen layers)
  const wide = [];
  for (const e of document.querySelectorAll('body *')) {
    if (!vis(e)) continue;
    const r = e.getBoundingClientRect();
    if (r.right > W + 2 || r.left < -2) wide.push((e.id ? '#' + e.id : e.tagName.toLowerCase() + (typeof e.className === 'string' && e.className ? '.' + e.className.trim().split(/\\s+/)[0] : '')) + ` ${Math.round(r.left)}..${Math.round(r.right)}`);
  }
  out.wide = wide.slice(0, 6);
  out.clipped = [...document.querySelectorAll('header button, header .chip')].filter(e => vis(e) && e.scrollWidth > e.clientWidth + 2).map(e => '#' + (e.id || e.className));
  return out;
}"""


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Quiet, directory=ROOT))
threading.Thread(target=srv.serve_forever, daemon=True).start()
url = f"http://127.0.0.1:{srv.server_address[1]}/index.html"
problems, report = [], {}

with sync_playwright() as p:
    b = p.chromium.launch()
    for name, w, h, scale, touch in VIEWPORTS:
        if ONLY and name != ONLY:
            continue
        ctx = b.new_context(viewport={"width": w, "height": h}, device_scale_factor=min(scale, 2), is_mobile=touch and w < 1000, has_touch=touch)
        pg = ctx.new_page()
        errs = []
        pg.on("pageerror", lambda e: errs.append(str(e)))
        pg.goto(url)
        pg.wait_for_timeout(1500)
        pick = pg.locator("#pauth .pa-tile", has_text="Demo")
        if pick.count():
            pick.first.click()
        pg.wait_for_timeout(1200)
        res = {"main": pg.evaluate(MEASURE, None)}
        pg.screenshot(path=f"{OUT}/{name}-main.png")
        if res["main"]["pageWide"] > 2:
            problems.append(f"{name}: page {res['main']['pageWide']}px wider than the screen ({', '.join(res['main']['wide'])})")
        for oname, open_js, sel, close_js in OVERLAYS:
            pg.evaluate(open_js)
            pg.wait_for_timeout(700)
            m = pg.evaluate(MEASURE, sel)
            res[oname] = m
            pg.screenshot(path=f"{OUT}/{name}-{oname.replace(' ', '_')}.png")
            if m.get("missing"):
                problems.append(f"{name} / {oname}: didn't open")
            elif sel and any(m["off"].values()):
                problems.append(f"{name} / {oname}: off screen by {m['off']} (box {m['box']})")
            if m["pageWide"] > 2:
                problems.append(f"{name} / {oname}: page {m['pageWide']}px wider than the screen ({', '.join(m.get('wide', []))})")
            pg.evaluate(close_js)
            pg.wait_for_timeout(250)
        for k, v in res.items():
            if v.get("clipped"):
                problems.append(f"{name} / {k}: label cut off in {v['clipped']}")
        if errs:
            problems.append(f"{name}: script errors {errs[:2]}")
        report[name] = res
        ctx.close()
    b.close()
srv.shutdown()
json.dump(report, open(f"{OUT}/report.json", "w"), indent=1)
print("\n".join(problems) or "all fit")
