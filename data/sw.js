// Shantyman display app: lets the now-playing display install as an app and open without the
// network. Pages and scripts come from the radio first (so an update shows at once) and from this
// copy when the radio can't be reached; the API, sign-in and live connection always go to the radio.
// Scene videos are kept separately by scapes.js (Cache Storage "shantyman-scapes-v1").
const SHELL = 'shantyman-shell-v1';
const PRECACHE = ['display.html', 'press.js', 'vis.js', 'vis-plugins.js', 'scapes.js', 'login.js', 'qrcode.js', 'icon.svg', 'display-manifest.json'];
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
  }).catch(() => caches.match(r, { ignoreSearch: true }).then(m => m || Response.error())));
});
