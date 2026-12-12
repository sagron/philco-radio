// Find my radio: a phone on the home Wi-Fi opens /find and is shown the radios on the same
// internet connection, so nobody needs ".local" names to work (Philips Hue finds bridges the same way).
//
// A radio reports its local address (POST /announce {ip, id}) when it starts, when the address
// changes and then hourly, unless its owner switched this off, so the page lists the radios on the
// network. Only private addresses are kept (no way to point people at some other site), for 2 hours
// after the last report (a radio switched off drops off the list), grouped by the public address it came from, with the
// radio's name on the home network ("shantyman", shown as shantyman.local: it stays when the
// router gives the radio a new address) and no other names.
// Several homes can share one public address (carrier-grade NAT), so the page shows just numbers.
import crypto from 'node:crypto';
import { store } from './store.mjs';
import { rate } from './registry.mjs';
import { page, esc } from './oauth.mjs';
import { privateIp } from './netutil.mjs';

const now = () => Math.floor(Date.now() / 1000);
const KEEP = 7200, MAX = 8;  // one missed hourly report; up to 8 radios per connection
const keyFor = ip => 'here#' + crypto.createHash('sha256').update(String(ip)).digest('hex').slice(0, 32);

export { privateIp };

// {ip, id} = here I am; {id, forget: true} = take me off (the owner turned it off), so the radio
// doesn't linger on the page for the next 2 hours.
export async function announce(body, ip) {
  const addr = String(body?.ip || ''), id = String(body?.id || '').replace(/[^0-9a-f]/gi, '').toLowerCase().slice(0, 32), forget = body?.forget === true;
  if (id.length < 8 || (!forget && !privateIp(addr))) return { status: 400, body: { error: 'bad_request' } };
  // Up to 8 radios on one connection, each reporting hourly, restarting or retrying now and then.
  if (!(await rate(`here#${ip}#${Math.floor(now() / 3600)}`, 60, 3600))) return { status: 429, body: { error: 'slow_down' } };
  const k = keyFor(ip), cur = (await store().get(k)) || { radios: {} };
  const radios = Object.fromEntries(Object.entries(cur.radios || {}).filter(([, r]) => r.t > now() - KEEP));
  if (forget) delete radios[id];
  else radios[id] = { ip: addr, t: now(), ...(okName(body.name) ? { name: String(body.name) } : {}), ...(okLocal(body.local) ? { local: String(body.local).toLowerCase() } : {}) };
  const kept = Object.entries(radios).sort((a, b) => b[1].t - a[1].t).slice(0, MAX);
  await store().put(k, { radios: Object.fromEntries(kept), exp: now() + KEEP });
  return { status: 200, body: { ok: true } };
}

export async function found(ip) {
  return (await foundRadios(ip)).map(r => r.ip);
}
async function foundRadios(ip) {
  const cur = await store().get(keyFor(ip));
  return Object.values(cur?.radios || {}).filter(r => r.t > now() - KEEP && privateIp(r.ip)).sort((a, b) => b.t - a.t)
    .map(r => ({ ip: r.ip, ...(okName(r.name) ? { name: r.name } : {}), ...(okLocal(r.local) ? { local: r.local } : {}) }));
}
// A radio's name on the home network, without ".local": one DNS label.
const okLocal = n => /^[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$/i.test(String(n || ''));

// One radio by its id, still only among those on the asker's own connection: the app and setup
// page use it to follow their radio to a new address. The id narrows the list; it opens nothing.
// A radio's own name (<12-character id>.r.<RADIO_DOMAIN>), when it has a certificate for it: links use
// it so the browser doesn't warn. Only radio names on our own domain, so the page can't send people
// elsewhere (nor to our own service names).
function okName(n) {
  const d = (process.env.RADIO_DOMAIN || '').toLowerCase().replace(/[^a-z0-9.-]/g, ''), l = (process.env.RADIO_SUBDOMAIN || 'r').toLowerCase().replace(/[^a-z0-9-]/g, '');
  return !!d && new RegExp(`^[a-z2-9]{12}\\.${l}\\.${d.replace(/\./g, '\\.')}$`).test(String(n || ''));
}
const cleanId = s => String(s || '').replace(/[^0-9a-f]/gi, '').toLowerCase().slice(0, 32);
export async function where(id, ip) {
  id = cleanId(id);
  if (id.length < 8) return null;
  const r = (await store().get(keyFor(ip)))?.radios?.[id];
  return r && r.t > now() - KEEP && privateIp(r.ip) ? { ip: r.ip, ...(okName(r.name) ? { name: r.name } : {}) } : null;
}
// Only a plain path on the radio goes along (no other host, no scheme).
export const safePath = p => (/^\/[A-Za-z0-9._~\/-]*(\?[A-Za-z0-9._~=&%-]*)?$/.test(String(p || '')) && !String(p).startsWith('//') ? String(p) : '/');

export async function findPage(ip, q = {}) {
  // Looking for one radio (the app lost it): straight there when it's found, else keep looking.
  if (q.id) {
    const at = await where(q.id, ip);
    if (at) return { redirect: `https://${at.name || at.ip}${safePath(q.p)}` };
    const brand = esc(process.env.BRAND || 'Shantyman');
    return { html: page(`Finding Your ${brand}`, `<div class="box"><h1>${brand}</h1><p>Looking for your radio on this network…</p><p>This page checks again every 10 seconds. Make sure this phone is on your home Wi-Fi and the radio is switched on.</p></div>`, { site: true }).replace('<head>', '<head><meta http-equiv="refresh" content="10">') };
  }
  const seen = new Set(), list = (await foundRadios(ip)).filter(r => !seen.has(r.ip) && seen.add(r.ip));
  const brand = esc(process.env.BRAND || 'Shantyman');
  const warn = '<p>Your browser will warn that the connection isn\'t private: the radio makes its own certificate. Choose to continue (on iPhone: <i>Show Details → visit this website</i>).</p>';
  const body = list.length
    ? `<h1>${brand}</h1><p>${list.length === 1 ? 'Your radio is here:' : 'Radios on this network:'}</p>${list.map(a =>
        `<p><a href="https://${esc(a.name || a.ip)}/" style="display:block;text-align:center;background:#f2a541;color:#1a1206;padding:12px;border-radius:10px;font:600 20px ui-monospace,monospace;text-decoration:none">${esc(a.ip)}</a></p>` +
        (a.local ? `<p style="text-align:center;margin-top:-4px">or <a style="color:#f7c67a" href="https://${esc(a.local)}.local/">${esc(a.local)}.local</a>: that name stays when the router gives the radio a new address.</p>` : '')).join('')}${list.every(a => a.name) ? '' : warn}<p>Bookmark it, or tap <i>Share → Add to Home Screen</i> once it opens.</p>`
    : `<h1>${brand}</h1><p class="err">No radio found yet.</p><p>Check that this phone is on your home Wi-Fi (not mobile data), wait a minute after setup and reload. Radios show here while they're switched on (unless their owner turned this off in the app).</p><p>Or open <b>https://<i>radio name</i>.local</b> (for a new radio, <a style="color:#f7c67a" href="https://shantyman.local/">https://shantyman.local</a>), or look for the radio in your router's list of devices.</p>`;
  return { html: page(`Find Your ${brand}`, `<div class="box">${body}</div>`, { site: true }) };
}
