"""Open every tab and overlay of the radio app (data/index.html, demo mode) at common screen sizes and
report what doesn't fit: pages wider than the screen, things past the edges, dialogs off screen.

python3 -I tools/app_layouts.py <dir with app.html> <out dir> [only-viewport-name]

The dir holds data/index.html as app.html with `window.SHANTYMAN_DEMO = true` set in <head>, plus
the scripts it loads from data/. Needs Python Playwright with Chromium. "all fit" when clean.
"""
import functools, http.server, json, os, sys, threading

from playwright.sync_api import sync_playwright

ROOT, OUT = sys.argv[1], sys.argv[2]
ONLY = sys.argv[3] if len(sys.argv) > 3 else None
os.makedirs(OUT, exist_ok=True)

VIEWPORTS = [
    ("phone-small", 360, 740, True), ("phone", 393, 852, True), ("phone-large", 430, 932, True),
    ("phone-landscape", 852, 393, True), ("tablet-portrait", 768, 1024, True), ("tablet-landscape", 1024, 768, True),
    ("laptop", 1366, 768, False), ("desktop", 1920, 1080, False),
]
TABS = ["radio", "sound", "stations", "setup"]

# Things past the screen's sides, except inside a strip that scrolls sideways on purpose.
MEASURE = """() => {
  const W = document.documentElement.clientWidth, H = innerHeight;
  const vis = e => { const s = getComputedStyle(e), r = e.getBoundingClientRect(); return s.display !== 'none' && s.visibility !== 'hidden' && r.width > 0 && r.height > 0; };
  const inScroller = e => { for (let p = e.parentElement; p && p !== document.body; p = p.parentElement) { const o = getComputedStyle(p).overflowX; if (o === 'auto' || o === 'scroll' || o === 'hidden') return true; } return false; };
  const name = e => e.id ? '#' + e.id : e.tagName.toLowerCase() + (typeof e.className === 'string' && e.className.trim() ? '.' + e.className.trim().split(/\\s+/)[0] : '') + (e.textContent ? ' "' + e.textContent.trim().slice(0, 24) + '"' : '');
  const wide = [];
  for (const e of document.querySelectorAll('body *')) {
    const r = e.getBoundingClientRect();
    if (!(r.right > W + 1 || r.left < -1) || !r.width || !r.height) continue;  // cheap test first
    if (!vis(e) || inScroller(e)) continue;
    wide.push(`${name(e)} ${Math.round(r.left)}..${Math.round(r.right)}`);
    if (wide.length >= 8) break;
  }
  // Dialogs and sheets: all of their box on screen
  const off = [];
  for (const e of document.querySelectorAll('.uidlg > *, #pauth > *, #plib > *')) {
    if (!vis(e)) continue;
    const r = e.getBoundingClientRect();
    if (r.left < -1 || r.right > W + 1 || r.top < -1 || r.bottom > H + 1) off.push(`${name(e)} [${Math.round(r.left)},${Math.round(r.top)},${Math.round(r.right)},${Math.round(r.bottom)}]`);
  }
  return { pageWide: document.documentElement.scrollWidth - W, wide: wide.slice(0, 8), off };
}"""


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Quiet, directory=ROOT))
threading.Thread(target=srv.serve_forever, daemon=True).start()
url = f"http://127.0.0.1:{srv.server_address[1]}/app.html"
problems = []


def check(where, m):
    if m["pageWide"] > 2:
        problems.append(f"{where}: page {m['pageWide']}px wider than the screen")
    if m["wide"]:
        problems.append(f"{where}: past the edge: {'; '.join(m['wide'])}")
    if m["off"]:
        problems.append(f"{where}: dialog off screen: {'; '.join(m['off'])}")


with sync_playwright() as p:
    b = p.chromium.launch()
    for name, w, h, touch in VIEWPORTS:
        if ONLY and name != ONLY:
            continue
        ctx = b.new_context(viewport={"width": w, "height": h}, device_scale_factor=1, is_mobile=touch and w < 1000, has_touch=touch)
        pg = ctx.new_page()
        errs = []
        pg.on("pageerror", lambda e: errs.append(str(e)))
        pg.goto(url)
        pg.wait_for_timeout(1500)
        check(f"{name} / profile picker", pg.evaluate(MEASURE))
        pg.screenshot(path=f"{OUT}/{name}-profiles.png")
        pick = pg.locator("#pauth .pa-tile", has_text="Demo")
        if pick.count():
            pick.first.click()
        pg.wait_for_timeout(800)
        print(name, flush=True)
        for t in TABS:
            pg.evaluate(f"(b => b && b.click())(document.querySelector('#tabbar [data-tab=\"{t}\"], #tabbar button[data-go=\"{t}\"]'))")
            pg.wait_for_timeout(500)
            # every collapsed section open, so nothing hides from the check
            pg.evaluate("document.querySelectorAll('details').forEach(d => d.open = true)")
            pg.wait_for_timeout(300)
            check(f"{name} / {t}", pg.evaluate(MEASURE))
            pg.screenshot(path=f"{OUT}/{name}-{t}.png", full_page=True)
        pg.evaluate("(() => { if (typeof uiAsk === 'function') uiAsk('Forget the Home Assistant address and token? Moods keep their devices but stop switching them until it is set up again.', 'Forget', true); })()")
        pg.wait_for_timeout(400)
        check(f"{name} / dialog", pg.evaluate(MEASURE))
        pg.screenshot(path=f"{OUT}/{name}-dialog.png")
        pg.evaluate("document.querySelectorAll('.uidlg').forEach(d => d.remove())")
        pg.evaluate("(() => { if (window.ShantymanLibrary && ShantymanLibrary.open) ShantymanLibrary.open(); })()")
        pg.wait_for_timeout(600)
        check(f"{name} / library", pg.evaluate(MEASURE))
        pg.screenshot(path=f"{OUT}/{name}-library.png")
        if errs:
            problems.append(f"{name}: script errors {errs[:2]}")
        ctx.close()
    b.close()
srv.shutdown()
print("\n".join(problems) or "all fit")
