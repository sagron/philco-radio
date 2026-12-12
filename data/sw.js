// Shantyman display app: lets the now-playing display install as an app and open without the
// network. Pages and scripts come from the radio first (so an update shows at once) and scripts from
// this copy when the radio can't be reached (a page gets a note instead); the API, sign-in and live connection always go to the radio.
// Scene videos are kept separately by scapes.js (Cache Storage "shantyman-scapes-v1").
const SHELL = 'shantyman-shell-v1';
const PRECACHE = ['display.html', 'press.js', 'vis.js', 'vis-plugins.js', 'scapes.js', 'login.js', 'qrcode.js', 'icon.svg', 'icon-maskable.svg', 'display-manifest.json'];
self.addEventListener('install', e => {
  e.waitUntil(caches.open(SHELL).then(c => Promise.all(PRECACHE.map(u => c.add(u).catch(() => {})))).then(() => self.skipWaiting()));
});
self.addEventListener('activate', e => e.waitUntil(self.clients.claim()));
self.addEventListener('fetch', e => {
  const r = e.request, u = new URL(r.url);
  if (r.method !== 'GET' || u.origin !== location.origin) return;                 // scenes, weather etc.: the browser's own way
  if (/^\/(api|ws|auth|login|logout|guest|setup)/.test(u.pathname) || u.pathname.endsWith('.wav')) return;
  e.respondWith(fetch(r).then(res => {
    // Not the sign-in page the radio sends in a page's place (it says no-store): keep the real page.
    if (res.ok && res.type === 'basic' && !/no-store/.test(res.headers.get('Cache-Control') || '')) { const copy = res.clone(); caches.open(SHELL).then(c => c.put(r, copy)); }
    return res;
  }).catch(() => r.mode === 'navigate' ? unreachable() : caches.match(r, { ignoreSearch: true }).then(m => m || Response.error())));
});
// A page that can't be fetched gets this note, never the saved copy: the saved copy waits for the
// radio before showing anything, and it would hide the browser's own warning when the radio's
// certificate is new (the browser then refuses it, which looks the same from here as no radio).
function unreachable() {
  const html = '<!DOCTYPE html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">' +
    '<title>Can’t reach the radio</title><body style="font:16px system-ui;background:#111;color:#eee;max-width:32em;margin:3em auto;padding:0 1em">' +
    '<h1 style="font-size:1.4em">Can’t reach the radio</h1>' +
    '<p>Check that it’s on and on the same network. Trying again every 10 seconds.</p>' +
    '<p>If it is on, your browser may not trust the radio’s certificate any more (it makes a new one after some updates). ' +
    'Clear this site’s data in the browser settings, open the radio’s address again and accept the warning.</p>' +
    '<p><button onclick="location.reload()" style="font:inherit;padding:.5em 1em">Try again</button></p>' +
    '<script>setTimeout(() => location.reload(), 10000)</script>';
  return new Response(html, { status: 503, headers: { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' } });
}
