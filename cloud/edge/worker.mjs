// Shantyman's front door on Cloudflare (Workers, free plan). One small Worker answers:
//   shantyman.app            the homepage (home.html, bundled), /screen, /make-it-yours, /room (the virtual room), /privacy, /terms and /voice (Alexa and Google help)
//   www.shantyman.app        → shantyman.app (permanent redirect)
//   find.shantyman.app       Find my radio: /find on the voice service (/ = the page, /where = the lookup)
//   api.shantyman.app        the voice service as is (radios, account linking, Google)
// To the voice service (AWS Lambda function URL, secret ORIGIN_URL) it passes the visitor's real address,
// which Find my radio needs, with a shared secret (EDGE_SECRET) so nobody else can claim an address.
// Both secrets are set by cf-setup.sh from AWS, so the function's address isn't in the repo.
// Deployed by cloud/cf-setup.sh.
// Firewall (setup.sh.in, "Shantyman:" rules): new pages on shantyman.app need nothing as long as they
// only GET; a page that POSTs, or a new name (like find. or scapes.), needs the rules updated too, and
// new voice-service addresses go in the api rule (test/firewall.test.mjs checks those).
import home from './home.html';
import privacy from './privacy.html';
import terms from './terms.html';
import voiceHelp from './voice-help.html';  // the Alexa and Google customer guide
import room from './room.html';
import screen from './screen.html';  // The Screen
import yours from './yours.html';    // Make It Yours
import voiceTpl from './voice.html';  // the look for the voice service's own pages (made by bundle.py from home.html)
import voiceParts from './assets/voice-parts.json.txt';         // the virtual room
import roomJs from './assets/room.js.txt';  // the privacy notice (docs/privacy.html, copied by bundle.py)
import homeJs from './assets/home.js.txt';   // served as files, not run here (.txt = text to Wrangler)
import visJs from './assets/vis-plugins.js.txt';
// The porthole icon (docs/brand), as base64 text: the header mark, favicons and the home-screen icon.
import mark96 from './assets/mark-96.png.b64.txt';
import mark64 from './assets/mark-64.png.b64.txt';
import mark32 from './assets/mark-32.png.b64.txt';
import apple180 from './assets/apple-180.png.b64.txt';
const ICONS = { '/icon-96.png': mark96, '/icon-64.png': mark64, '/favicon.ico': mark32, '/favicon-32.png': mark32, '/apple-touch-icon.png': apple180 };
const png = b64 => Uint8Array.from(atob(b64.trim()), c => c.charCodeAt(0));  // the display's own visualizers, for the jukebox (copied from data/ by bundle.py)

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
      const pages = { '/screen': screen, '/make-it-yours': yours, '/terms': terms, '/voice': voiceHelp };
      if (/^\/build(\.html)?\/?$/.test(u.pathname)) return Response.redirect(`https://${apex}/make-it-yours`, 301);  // its old name
      const pg = pages[u.pathname.replace(/\/$/, '').replace(/\.html$/, '')];
      if (pg) return new Response(pg, { headers: { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'public, max-age=600', ...SECURITY } });
      if (u.pathname === '/privacy' || u.pathname === '/privacy.html')
        return new Response(privacy, { headers: { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'public, max-age=600', ...SECURITY } });
      if (u.pathname === '/js/home.js' || u.pathname === '/js/vis-plugins.js' || u.pathname === '/js/room.js')
        return new Response(u.pathname === '/js/home.js' ? homeJs : u.pathname === '/js/room.js' ? roomJs : visJs, { headers: { 'content-type': 'text/javascript; charset=utf-8', 'cache-control': 'public, max-age=3600', ...SECURITY } });
      if (ICONS[u.pathname])
        return new Response(png(ICONS[u.pathname]), { headers: { 'content-type': 'image/png', 'cache-control': 'public, max-age=86400', ...SECURITY } });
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
    if (!env.ORIGIN_URL) return new Response('The voice service is not connected yet', { status: 503 });
    const origin = new URL(env.ORIGIN_URL), target = new URL(path + u.search, origin);
    const h = new Headers(req.headers);
    for (const k of HOP) h.delete(k);
    h.set('x-shantyman-edge', env.EDGE_SECRET);
    h.set('x-shantyman-client-ip', req.headers.get('cf-connecting-ip') || '');
    h.set('x-forwarded-host', host);
    const res = await fetch(target, { method: req.method, headers: h, body: ['GET', 'HEAD'].includes(req.method) ? undefined : req.body, redirect: 'manual' });
    // The voice service's own pages (sign-in, Find My Radio) get the site's current header, footer and
    // styles here, so their look ships with this Worker. Only its marked pages; anything else passes as is.
    if ((res.headers.get('content-type') || '').startsWith('text/html')) {
      const html = await res.text();
      const dressed = dress(html);
      const out = new Response(dressed, { status: res.status, headers: res.headers });
      out.headers.delete('content-length');
      const loc = out.headers.get('location');
      if (loc && loc.startsWith(origin.origin)) {
        const p = loc.slice(origin.origin.length);
        out.headers.set('location', host === `find.${apex}` && p.startsWith('/find') ? `https://${host}${p.slice(5) || '/'}` : `https://${host}${p}`);
      }
      return out;
    }
    const out = new Response(res.body, res);
    const loc = out.headers.get('location');  // keep visitors on our names, not the function's
    if (loc && loc.startsWith(origin.origin)) {
      const p = loc.slice(origin.origin.length);
      out.headers.set('location', host === `find.${apex}` && p.startsWith('/find') ? `https://${host}${p.slice(5) || '/'}` : `https://${host}${p}`);
    }
    return out;
  },
};

// A voice-service page (marked <meta name="shantyman-page">, its body between <!--content--> marks) in the
// site's look; anything else comes back unchanged.
const PARTS = JSON.parse(voiceParts);
function dress(html) {
  const mode = (html.match(/<meta name="shantyman-page" content="(site|plain)">/) || [])[1];
  const a = html.indexOf('<!--content-->'), b = html.indexOf('<!--/content-->');
  if (!mode || a < 0 || b < a) return html;
  const site = mode === 'site';
  const title = (html.match(/<title>([^<]*)<\/title>/) || [, 'Shantyman'])[1];
  const refresh = (html.match(/<meta http-equiv="refresh" content="\d+">/) || [''])[0];
  const fill = { TITLE: title, HEAD: refresh, MARK: site ? PARTS.MARK_SITE : PARTS.MARK_PLAIN, NAV: site ? PARTS.NAV_SITE : '',
    LINKS: site ? PARTS.LINKS_SITE : PARTS.LINKS_PLAIN, CONTENT: html.slice(a + 14, b) };
  return voiceTpl.replace(/\{\{(TITLE|HEAD|MARK|NAV|LINKS|CONTENT)\}\}/g, (_, k) => fill[k]);
}

const SECURITY = {
  'strict-transport-security': 'max-age=63072000; includeSubDomains; preload',
  'x-content-type-options': 'nosniff',
  'referrer-policy': 'strict-origin-when-cross-origin',
  'content-security-policy': "default-src 'none'; script-src 'self'; style-src 'unsafe-inline'; img-src 'self' data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'",
};
