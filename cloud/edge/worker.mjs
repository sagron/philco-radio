// Shantyman's front door on Cloudflare (Workers, free plan). One small Worker answers:
//   shantyman.app            the homepage (home.html, bundled), /room (the virtual room) and /privacy
//   www.shantyman.app        → shantyman.app (permanent redirect)
//   find.shantyman.app       Find my radio: /find on the voice service (/ = the page, /where = the lookup)
//   api.shantyman.app        the voice service as is (radios, account linking, Google)
// To the voice service (AWS Lambda function URL, env ORIGIN) it passes the visitor's real address,
// which Find my radio needs, with a shared secret (EDGE_SECRET) so nobody else can claim an address.
// Deployed by cloud/cf-setup.sh.
import home from './home.html';
import privacy from './privacy.html';
import room from './room.html';         // the virtual room
import roomJs from './assets/room.js.txt';  // the privacy notice (docs/privacy.html, copied by bundle.py)
import homeJs from './assets/home.js.txt';   // served as files, not run here (.txt = text to Wrangler)
import visJs from './assets/vis-plugins.js.txt';  // the display's own visualizers, for the jukebox (copied from data/ by bundle.py)

const HOP = ['host', 'cf-connecting-ip', 'cf-ipcountry', 'cf-ray', 'cf-visitor', 'x-forwarded-for', 'x-forwarded-proto', 'x-real-ip', 'x-shantyman-edge', 'x-shantyman-client-ip'];

export default {
  async fetch(req, env) {
    const u = new URL(req.url), host = u.hostname.toLowerCase(), apex = env.APEX;
    if (host === `www.${apex}`) return Response.redirect(`https://${apex}${u.pathname}${u.search}`, 301);
    if (host === apex) {
      if (u.pathname === '/' || u.pathname === '/index.html')
        return new Response(home, { headers: { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'public, max-age=600', ...SECURITY } });
      if (u.pathname === '/room' || u.pathname === '/room/')
        return new Response(room, { headers: { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'public, max-age=600', ...SECURITY } });
      if (u.pathname === '/privacy' || u.pathname === '/privacy.html')
        return new Response(privacy, { headers: { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'public, max-age=600', ...SECURITY } });
      if (u.pathname === '/js/home.js' || u.pathname === '/js/vis-plugins.js' || u.pathname === '/js/room.js')
        return new Response(u.pathname === '/js/home.js' ? homeJs : u.pathname === '/js/room.js' ? roomJs : visJs, { headers: { 'content-type': 'text/javascript; charset=utf-8', 'cache-control': 'public, max-age=3600', ...SECURITY } });
      if (u.pathname === '/find' || u.pathname.startsWith('/find/')) return Response.redirect(`https://find.${apex}${u.pathname.slice(5) || '/'}${u.search}`, 302);
      return new Response('Not found', { status: 404, headers: SECURITY });
    }
    let path = u.pathname;
    if (host === `find.${apex}`) {
      if (path === '/' || path === '') path = '/find';
      else if (path === '/where') path = '/find/where';
      else if (!path.startsWith('/find')) return new Response('Not found', { status: 404 });
    } else if (host !== `api.${apex}`) {
      return new Response('Not found', { status: 404 });
    }
    const origin = new URL(env.ORIGIN), target = new URL(path + u.search, origin);
    const h = new Headers(req.headers);
    for (const k of HOP) h.delete(k);
    h.set('x-shantyman-edge', env.EDGE_SECRET);
    h.set('x-shantyman-client-ip', req.headers.get('cf-connecting-ip') || '');
    h.set('x-forwarded-host', host);
    const res = await fetch(target, { method: req.method, headers: h, body: ['GET', 'HEAD'].includes(req.method) ? undefined : req.body, redirect: 'manual' });
    const out = new Response(res.body, res);
    const loc = out.headers.get('location');  // keep visitors on our names, not the function's
    if (loc && loc.startsWith(origin.origin)) {
      const p = loc.slice(origin.origin.length);
      out.headers.set('location', host === `find.${apex}` && p.startsWith('/find') ? `https://${host}${p.slice(5) || '/'}` : `https://${host}${p}`);
    }
    return out;
  },
};

const SECURITY = {
  'strict-transport-security': 'max-age=63072000; includeSubDomains; preload',
  'x-content-type-options': 'nosniff',
  'referrer-policy': 'strict-origin-when-cross-origin',
  'content-security-policy': "default-src 'none'; script-src 'self'; style-src 'unsafe-inline'; img-src 'self' data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'",
};
