// The one Lambda function behind Shantyman voice control (deployed by cloud/deploy.sh):
//   - Alexa smart home directives (invoked by the skill, by ARN)
//   - Google Home fulfillment at <function URL>/google
//   - account linking for both at <function URL>/auth and /token (oauth.mjs)
//   - radios setting themselves up at /register, and their own calls at /radio (registry.mjs)
// Many radios share it. Each request's token names one link; a link names the radios (and, for
// each, the profile) it may reach. Device ids carry their radio ("<radio>:<device>"), and a
// request for a radio that isn't in its link is refused before anything is read or sent.
// The radios are AWS IoT things "shantyman-<id>": we read a thing's shadow for its state and
// publish commands to shantyman/<thing>/cmd.
import crypto from 'node:crypto';
import * as alexa from './alexa.mjs';
import * as google from './google.mjs';
import * as oauth from './oauth.mjs';
import * as reg from './registry.mjs';
import * as demo from './demo.mjs';
import * as M from './model.mjs';
import { store } from './store.mjs';
import * as find from './find.mjs';
import * as push from './push.mjs';

const ONLINE_SEC = 11 * 60;  // radios report at least every 5 minutes
const SEP = ':';

let iot;
async function client() {
  if (!iot) {
    const sdk = await import('@aws-sdk/client-iot-data-plane');
    // IoT Core may be in another region than the function (Alexa needs the function in
    // us-east-1 / eu-west-1 / us-west-2; the radios' connections can live anywhere).
    const region = process.env.IOT_REGION || (process.env.IOT_ENDPOINT || '').match(/\.iot\.([a-z0-9-]+)\.amazonaws\.com/)?.[1];
    iot = { sdk, c: new sdk.IoTDataPlaneClient({ endpoint: `https://${process.env.IOT_ENDPOINT}`, ...(region ? { region } : {}) }) };
  }
  return iot;
}

// Tests stand in for AWS IoT here: useRadios({read(thing) → {state, online}, publish(thing, msg)}).
let fake = null;
export function useRadios(x) { fake = x; cached.clear(); }

// Shadows are read once or twice per request; a short cache spares the second read.
const cached = new Map();
async function readShadow(thing) {
  if (fake) return fake.read(thing);
  const c = cached.get(thing);
  if (c && Date.now() - c.at < 2000) return c.v;
  let v;
  try {
    const { sdk, c: cl } = await client();
    const r = await cl.send(new sdk.GetThingShadowCommand({ thingName: thing }));
    const doc = JSON.parse(Buffer.from(r.payload).toString());
    const ts = doc.metadata?.reported?.power?.timestamp || 0;
    v = { state: doc.state?.reported || {}, online: Date.now() / 1000 - ts < ONLINE_SEC };
  } catch (e) {
    console.log('shadow read failed:', e.name || e.message);
    v = { state: {}, online: false };
  }
  cached.set(thing, { at: Date.now(), v });
  return v;
}
async function publish(thing, msg) {
  if (fake) return fake.publish(thing, msg);
  const { sdk, c } = await client();
  await c.send(new sdk.PublishCommand({ topic: `shantyman/${thing}/cmd`, qos: 1, payload: Buffer.from(JSON.stringify(msg)) }));
}

// The radio's state as one link sees it: everyone's scenes and moods plus the link's profile's own,
// as name lists with their ids beside them (the Alexa and Google modules work with names).
export function forProfile(state, prof) {
  const st = { ...state, voiceProfile: prof };
  const mine = (state.mine || {})[prof] || {};
  for (const [k, ids] of [['scenes', 'sceneIds'], ['moods', 'moodIds']]) {
    const all = [...(Array.isArray(state[k]) ? state[k] : []), ...(mine[k] || [])];
    if (all.length && typeof all[0] === 'object') { st[k] = all.map(x => x.name); st[ids] = all.map(x => x.id); }
  }
  if (typeof state.scene === 'string') st.scene = (st.sceneIds || []).indexOf(state.scene);
  delete st.mine;
  return st;
}

// What the Alexa and Google modules need for one radio. The link's profile rides along in the
// state (favorites by number use it) and on every command (the radio uses it for favorites).
function radioDeps(rid, entry) {
  const thing = reg.thingOf(rid);
  return {
    verify: async () => true,  // the token was checked once, before the request was split up
    version: '',
    getState: async () => { const v = await readShadow(thing); return { state: forProfile(v.state, entry?.prof), online: v.online }; },
    send: cmds => publish(thing, { cmds, profile: entry?.prof, acct: entry?.acct }),
  };
}
// The demo radio has no shadow, so its changes are pushed to Alexa and Google here, after each command.
const demoBase = demo.deps(async () => true);
const demoDeps = {
  ...demoBase,
  async send(cmds) {
    const before = (await demoBase.getState()).state;
    await demoBase.send(cmds);
    const after = (await demoBase.getState()).state;
    await push.radioChanged('demo', before, after).catch(e => console.log('demo push failed:', e.message));
  },
};
// A radio's reported state as one link sees it, for live updates (push.mjs).
const viewFor = (state, l) => { const st = forProfile(state || {}, l.prof); return l.voice ? { ...st, name: l.voice } : st; };
// A radio as this link's assistant knows it: under its voice name (numbered if two share a name).
const named = (d, voice) => !voice ? d : { ...d, getState: async () => { const r = await d.getState(); return { ...r, state: { ...r.state, name: voice } }; } };
const depsFor = (link, rid) => named(rid === 'demo' ? demoDeps : radioDeps(rid, link.radios[rid]), link.radios[rid]?.voice);

// Two radios on one link with the same name would give Alexa/Google two "Shantyman Party"s, so the
// second is "Shantyman 2", the third "Shantyman 3"…, in the order they were linked (names compared
// ignoring case and spacing, skipping a number another radio really is called).
export function voiceNames(order, names) {
  const key = n => String(n).toLowerCase().replace(/\s+/g, ' ').trim();
  const taken = new Set(order.map(r => key(names[r])));
  const used = new Set(), out = {};
  for (const rid of order) {
    let name = names[rid], n = 1;
    while (used.has(key(name)) || (n > 1 && taken.has(key(name)))) name = `${names[rid]} ${++n}`;
    used.add(key(name));
    out[rid] = name;
  }
  return out;
}
// At discovery (Alexa) or SYNC (Google): read each radio once, number clashing names, and remember
// the result on the link so later requests use the same names.
async function namedDeps(link) {
  const rids = Object.keys(link.radios), raw = {}, names = {};
  for (const rid of rids) {
    const base = rid === 'demo' ? demoDeps : radioDeps(rid, link.radios[rid]);
    let p; raw[rid] = { ...base, getState: () => (p ||= base.getState()) };  // one read per radio
    names[rid] = M.displayName((await raw[rid].getState().catch(() => ({}))).state);
  }
  const voice = voiceNames(rids, names), out = {};
  let changed = false;
  for (const rid of rids) {
    const v = voice[rid] === names[rid] ? undefined : voice[rid];
    if (link.id && (link.radios[rid].voice || undefined) !== v) {
      changed = true;
      await store().setIn(`link#${link.id}`, 'radios', rid, { ...link.radios[rid], voice: v }).catch(() => {});
      // The radio's link list shows it ("Alexa calls this radio Shantyman 2").
      const r = await store().get(`radio#${rid}`).catch(() => null), cur = r?.links?.[link.id];
      if (cur) await store().setIn(`radio#${rid}`, 'links', link.id, { ...cur, voice: v }).catch(() => {});
      publish(reg.thingOf(rid), { cmd: 'voiceName', link: link.id, voice: v || '' }).catch(() => {});
    }
    out[rid] = named(raw[rid], v);
  }
  if (changed) reg.forgetCache();
  return out;
}

// "Used" notes for each radio's link list: at most hourly per link and radio.
const lastUsed = new Map();
function noteUse(link) {
  if (!link?.id) return;
  for (const rid of Object.keys(link.radios)) {
    const k = `${link.id}:${rid}`;
    if (Date.now() - (lastUsed.get(k) || 0) < 3600e3) continue;
    lastUsed.set(k, Date.now());
    publish(reg.thingOf(rid), { cmd: 'voiceUsed', link: link.id, t: Math.floor(Date.now() / 1000) }).catch(() => {});
  }
}
// A new link: each radio in it hears who linked, for which profile (shown in its settings).
async function tellLinked(id, link, who) {
  for (const [rid, e] of Object.entries(link?.radios || {}))
    await publish(reg.thingOf(rid), { cmd: 'voiceLinked', link: id, who, acct: e.acct, prof: e.prof, name: e.name, t: Math.floor(Date.now() / 1000) }).catch(() => {});
}

async function linkFor(token) {
  const isDemo = oauth.isDemo(oauth.check(token, 'access'));
  return oauth.verifyAccess(token, isDemo);
}
const split = full => { const i = String(full || '').indexOf(SEP); return i < 0 ? [null, full] : [full.slice(0, i), full.slice(i + 1)]; };

// ---- Alexa
function alexaError(d, type, message) {
  return { event: { header: { namespace: 'Alexa', name: 'ErrorResponse', messageId: crypto.randomUUID(), payloadVersion: '3', ...(d.header.correlationToken ? { correlationToken: d.header.correlationToken } : {}) },
    ...(d.endpoint ? { endpoint: { endpointId: d.endpoint.endpointId, ...(d.endpoint.scope ? { scope: d.endpoint.scope } : {}) } } : {}), payload: { type, message } } };
}
async function onAlexa(event) {
  const d = event.directive, { namespace: ns, name } = d.header;
  if (ns === 'Alexa.Authorization' && name === 'AcceptGrant') {
    // Linking with Send Alexa Events on: keep this link's event token, for live updates.
    const fail = message => ({ event: { header: { namespace: 'Alexa.Authorization', name: 'ErrorResponse', messageId: crypto.randomUUID(), payloadVersion: '3' }, payload: { type: 'ACCEPT_GRANT_FAILED', message } } });
    const link = await linkFor(d.payload?.grantee?.token);
    if (!link) return fail('Unknown link.');
    try { await push.acceptGrant(link.id || 'demo', String(d.payload?.grant?.code || '')); }
    catch (e) { console.log('accept grant failed:', e.message); return fail('Could not complete the grant.'); }
    return alexa.handle(event, { verify: async () => true });
  }
  const link = await linkFor(d.endpoint?.scope?.token || d.payload?.scope?.token);
  if (!link) return alexaError(d, 'INVALID_AUTHORIZATION_CREDENTIAL', 'Link the skill again.');
  noteUse(link);
  if (ns === 'Alexa.Discovery') {
    let out = null;
    const endpoints = [], deps = await namedDeps(link);
    for (const rid of Object.keys(link.radios)) {
      const r = await alexa.handle(event, deps[rid]);
      out ||= r;
      for (const e of r.event?.payload?.endpoints || []) endpoints.push(alexa.prefixed(e, rid + SEP));
    }
    out.event.payload.endpoints = endpoints;
    return out;
  }
  const full = d.endpoint?.endpointId;
  const [rid, base] = split(full);
  if (!rid || !link.radios[rid]) return alexaError(d, 'NO_SUCH_ENDPOINT', 'That device isn\'t linked any more. Say "Alexa, discover devices".');
  const ev = structuredClone(event);
  ev.directive.endpoint.endpointId = base;
  const out = await alexa.handle(ev, depsFor(link, rid));
  if (out.event?.endpoint) out.event.endpoint.endpointId = full;
  return out;
}

// ---- Google
async function onGoogle(body, bearer) {
  const link = await linkFor(bearer);
  if (!link) return { status: 401, body: { error: 'invalid_token' } };
  noteUse(link);
  const requestId = body.requestId, input = (body.inputs || [])[0] || {};
  const sub = (rid, payload, deps) => google.handle({ requestId, inputs: [{ intent: input.intent, payload }] }, bearer, deps || depsFor(link, rid));
  switch (input.intent) {
    case 'action.devices.SYNC': {
      const devices = [], deps = await namedDeps(link);
      for (const rid of Object.keys(link.radios)) {
        const r = await sub(rid, input.payload, deps[rid]);
        for (const dv of r.body?.payload?.devices || []) devices.push({ ...dv, id: rid + SEP + dv.id });
      }
      return { status: 200, body: { requestId, payload: { agentUserId: link.id || 'demo', devices } } };
    }
    case 'action.devices.QUERY': {
      const by = {}, out = {};
      for (const dv of input.payload?.devices || []) {
        const [rid, base] = split(dv.id);
        if (!rid || !link.radios[rid]) { out[dv.id] = { online: false, status: 'ERROR', errorCode: 'deviceNotFound' }; continue; }
        (by[rid] ||= []).push({ ...dv, id: base });
      }
      for (const [rid, devices] of Object.entries(by)) {
        const r = await sub(rid, { devices });
        for (const [id, st] of Object.entries(r.body?.payload?.devices || {})) out[rid + SEP + id] = st;
      }
      return { status: 200, body: { requestId, payload: { devices: out } } };
    }
    case 'action.devices.EXECUTE': {
      const results = [];
      for (const group of input.payload?.commands || []) {
        const by = {};
        for (const dv of group.devices || []) {
          const [rid, base] = split(dv.id);
          if (!rid || !link.radios[rid]) { results.push({ ids: [dv.id], status: 'ERROR', errorCode: 'deviceNotFound' }); continue; }
          (by[rid] ||= []).push({ ...dv, id: base });
        }
        for (const [rid, devices] of Object.entries(by)) {
          const r = await sub(rid, { commands: [{ devices, execution: group.execution }] });
          for (const c of r.body?.payload?.commands || []) results.push({ ...c, ids: (c.ids || []).map(id => rid + SEP + id) });
        }
      }
      return { status: 200, body: { requestId, payload: { commands: results } } };
    }
    case 'action.devices.DISCONNECT':
      if (link.id) await reg.endLink(link.id);
      return { status: 200, body: {} };
  }
  return { status: 400, body: { requestId, payload: { errorCode: 'protocolError' } } };
}

// ---- HTTP
function bodyOf(event) {
  if (!event.body) return '';
  return event.isBase64Encoded ? Buffer.from(event.body, 'base64').toString() : event.body;
}
const parseForm = event => Object.fromEntries(new URLSearchParams(bodyOf(event)));
const parseJson = event => { try { return JSON.parse(bodyOf(event) || '{}'); } catch { return null; } };
const json = (status, body) => ({ statusCode: status, headers: { 'content-type': 'application/json', 'cache-control': 'no-store' }, body: JSON.stringify(body) });

// The address a request really comes from. Straight to the function URL, AWS sets sourceIp from the
// connection, so it can't be faked. Behind your own domain on CloudFront, sourceIp is CloudFront's;
// then the viewer's address comes from CloudFront's CloudFront-Viewer-Address header, trusted only
// when the request also carries the secret header CloudFront adds on its way to the origin
// (ORIGIN_SECRET), so a request sent straight to the function URL can't claim another address.
export function clientIp(event) {
  const h = event.headers || {}, secret = process.env.ORIGIN_SECRET || '', direct = event.requestContext?.http?.sourceIp || '?';
  // Through our Cloudflare Worker (find.shantyman.app, api.shantyman.app): it passes the visitor's
  // address, trusted only with the shared secret (cloud/edge, set by cloud/cf-setup.sh).
  const passed = String(h['x-shantyman-client-ip'] || '');
  if (edgeOk(h) && passed && /^[0-9a-f.:]{3,45}$/i.test(passed)) return passed;
  const viewer = h['cloudfront-viewer-address'];
  if (!secret || !viewer || !safeEqual(h['x-origin-verify'] || '', secret)) return direct;
  return String(viewer).replace(/:\d+$/, '').replace(/^\[|\]$/g, '');  // "203.0.113.5:4433", "[2001:db8::1]:4433"
}
// The Worker's shared secret: the current one, or during a change (cf-setup.sh --rotate-edge-secret)
// the one before, so requests keep working while the Worker catches up.
function edgeOk(h) {
  const got = h['x-shantyman-edge'] || '';
  if (!got) return false;
  return [process.env.EDGE_SECRET, process.env.EDGE_SECRET_PREV].some(s => s && safeEqual(got, s));
}
// How a request reached us: 'edge' (our Worker, secret matches), 'bad' (says it's the Worker but the
// secret is wrong), 'cloudfront', or 'direct' (straight to the function URL).
export function via(event) {
  const h = event.headers || {};
  if (h['x-shantyman-edge']) return edgeOk(h) ? 'edge' : 'bad';
  if (process.env.ORIGIN_SECRET && safeEqual(h['x-origin-verify'] || '', process.env.ORIGIN_SECRET)) return 'cloudfront';
  return 'direct';
}
function safeEqual(a, b) {
  const x = Buffer.from(String(a)), y = Buffer.from(String(b));
  return x.length === y.length && crypto.timingSafeEqual(x, y);
}

export async function handler(event) {
  // A radio's shadow changed (AWS IoT rule on $aws/things/+/shadow/update/documents, set up by
  // cloud/push-setup.sh): tell the assistants linked to it. Only IoT can send this shape; URL and
  // Alexa requests always carry requestContext or directive.
  if (event.shantymanEvent === 'shadow' && !event.requestContext && !event.directive) {
    const m = /^shantyman-([a-z2-9]{12})$/.exec(String(event.thing || ''));
    if (!m) return { ok: false };
    const r = await push.radioChanged(m[1], event.before, event.after, viewFor);
    if (r.sent) console.log('pushed', r.sent, 'updates for', m[1]);
    return { ok: true, ...r };
  }
  if (event.directive) {  // Alexa
    const out = await onAlexa(event);
    console.log('alexa', event.directive.header.namespace, event.directive.header.name, out.event?.header?.name, event.directive.endpoint?.endpointId?.split(':').pop() || '');
    return out;
  }
  const http = event.requestContext?.http;
  if (!http) return { error: 'unknown event' };
  // ADDING AN ADDRESS HERE? The Cloudflare firewall only lets through the ones it lists (api rule in
  // cloud/edge/setup.sh.in: POSTS or the GET list); add it there too, rebuild with bundle.py and rerun
  // cf-setup.sh. test/firewall.test.mjs fails until the two match (it reads the path checks below).
  const path = event.rawPath || '/', method = http.method, h = event.headers || {}, ip = clientIp(event);
  // Through the Worker with the wrong secret: refuse rather than file everyone under Cloudflare's
  // shared addresses (Find my radio would mix households, and per-address limits would block all).
  const how = via(event);
  if (how === 'bad') { console.log('edge secret mismatch', path); return json(503, { error: 'edge_mismatch' }); }
  // Straight to the function URL skips the Cloudflare firewall. Refused once REQUIRE_EDGE=1 is set
  // (after checking nothing still uses this address: the log shows 'direct' lines for any that do).
  if (how === 'direct' && process.env.EDGE_SECRET) {
    console.log('direct', method, path);
    if (process.env.REQUIRE_EDGE === '1') return json(403, { error: 'use_api_shantyman_app' });
  }
  if (path === '/google' && method === 'POST') {
    const body = parseJson(event);
    if (!body) return json(400, { error: 'bad_request' });
    const r = await onGoogle(body, (h.authorization || '').replace(/^Bearer\s+/i, ''));
    console.log('google', body.inputs?.[0]?.intent, r.status);
    return json(r.status, r.body);
  }
  if (path === '/register' && method === 'POST') {
    const body = parseJson(event);
    if (!body) return json(400, { error: 'bad_request' });
    const r = await reg.register(body, ip);
    console.log('register', r.status, r.body.radio || '');
    return json(r.status, r.body);
  }
  if (path === '/radio' && method === 'POST') {
    const body = parseJson(event);
    if (!body) return json(400, { error: 'bad_request' });
    return json(...Object.values(await reg.radioApi(body)));
  }
  if (path === '/announce' && method === 'POST') {  // a radio just set up says where it is on its home network
    const body = parseJson(event);
    if (!body) return json(400, { error: 'bad_request' });
    return json(...Object.values(await find.announce(body, ip)));
  }
  if (path === '/find') {  // a phone on that home network looks for it (?id=…&p=… to follow one radio)
    const safe = { 'cache-control': 'no-store', 'x-frame-options': 'DENY', 'referrer-policy': 'no-referrer',
      'content-security-policy': "frame-ancestors 'none'; default-src 'none'; style-src 'unsafe-inline'; img-src https://shantyman.app" };
    if (!(await reg.rate(`findpage#${ip}#${Math.floor(Date.now() / 3600e3)}`, 300, 3600)))
      return { statusCode: 429, headers: { 'content-type': 'text/plain; charset=utf-8', ...safe }, body: 'Too many looks from here. Try again in a few minutes.' };
    const r = await find.findPage(ip, event.queryStringParameters || {});
    if (r.redirect) return { statusCode: 302, headers: { location: r.redirect, ...safe } };
    return { statusCode: 200, headers: { 'content-type': 'text/html; charset=utf-8', ...safe }, body: r.html };
  }
  if (path === '/find/where') {  // the app and setup page asking where their radio went (by id)
    if (!(await reg.rate(`where#${ip}#${Math.floor(Date.now() / 3600e3)}`, 900, 3600))) return json(429, { error: 'slow_down' });
    const at = await find.where((event.queryStringParameters || {}).id, ip);
    return { statusCode: 200, headers: { 'content-type': 'application/json', 'cache-control': 'no-store', 'access-control-allow-origin': '*' },
      body: JSON.stringify(at || {}) };
  }
  if (path === '/auth') {
    const r = await oauth.authorize(method, event.queryStringParameters || {}, parseForm(event), { ip });
    // The link page can't be framed by another site.
    const safe = { 'cache-control': 'no-store', 'x-frame-options': 'DENY', 'content-security-policy': "frame-ancestors 'none'; default-src 'none'; style-src 'unsafe-inline'; img-src https://shantyman.app; form-action https:", 'referrer-policy': 'no-referrer' };
    if (r.status === 302) return { statusCode: 302, headers: { location: r.location, ...safe } };
    return { statusCode: r.status, headers: { 'content-type': 'text/html; charset=utf-8', ...safe }, body: r.html };
  }
  if (path === '/token' && method === 'POST') {
    const basic = (h.authorization || '').startsWith('Basic ') ? h.authorization.slice(6) : '';
    const r = await oauth.token(parseForm(event), basic, { linked: tellLinked });
    return json(r.status, r.body);
  }
  return { statusCode: 200, headers: { 'content-type': 'text/plain' }, body: `${process.env.BRAND || 'Shantyman'} voice service` };
}
