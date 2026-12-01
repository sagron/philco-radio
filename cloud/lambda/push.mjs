// Live updates to Alexa and Google: when a radio's state changes (its shadow, through an AWS IoT
// rule; or the demo radio, after a command), each assistant linked to it hears at once, instead of
// showing old values until it next asks.
//   Alexa  ChangeReport for each device whose values changed; AddOrUpdateReport / DeleteReport when
//          the device list itself changed (a light added or renamed, a mood made).
//          Needs "Send Alexa Events" on in the skill: its messaging client id and secret are kept in
//          AWS's encrypted settings (/shantyman/alexa-events, JSON {clientId, clientSecret}), and each
//          link's own event token arrives with AcceptGrant at linking (alexaev#<link>).
//   Google Report State for changed devices; Request Sync when the device list changed.
//          Needs a service account key for the HomeGraph API (/shantyman/google-homegraph, the key
//          file's JSON).
// Either part stays off until its setting exists, so nothing here can break voice control.
import crypto from 'node:crypto';
import * as alexa from './alexa.mjs';
import * as google from './google.mjs';
import * as M from './model.mjs';
import { store } from './store.mjs';

const SEP = ':';
const now = () => Math.floor(Date.now() / 1000);

// ---- settings (AWS Systems Manager parameters), read once per container; tests replace them
let settings = null;
export function useSettings(x) { settings = x; tokenCache.clear(); }
const cachedParam = new Map();
async function param(name) {
  if (settings) return settings[name] ?? null;
  if (cachedParam.has(name)) return cachedParam.get(name);
  let v = null;
  try {
    const sdk = await import('@aws-sdk/client-ssm');
    const c = new sdk.SSMClient(process.env.CODES_REGION ? { region: process.env.CODES_REGION } : {});
    const r = await c.send(new sdk.GetParameterCommand({ Name: name, WithDecryption: true }));
    v = JSON.parse(r.Parameter.Value);
  } catch (e) {
    if (e.name !== 'ParameterNotFound') console.log('setting', name, 'unreadable:', e.name || e.message);
  }
  cachedParam.set(name, v);
  return v;
}
const alexaApp = () => param('/shantyman/alexa-events');
const googleKey = () => param('/shantyman/google-homegraph');

// ---- outgoing HTTP (tests replace it)
let http = async (url, init) => {
  const r = await fetch(url, { ...init, signal: AbortSignal.timeout(4000) });
  const text = await r.text();
  let body = null;
  try { body = JSON.parse(text); } catch { body = text; }
  return { status: r.status, body };
};
export function useHttp(fn) { http = fn; }

// ---- Alexa: each link's event token (Login with Amazon), from the grant code at linking
const tokenCache = new Map();
async function lwa(form) {
  const r = await http('https://api.amazon.com/auth/o2/token', {
    method: 'POST', headers: { 'content-type': 'application/x-www-form-urlencoded' }, body: new URLSearchParams(form).toString(),
  });
  if (r.status !== 200 || !r.body?.access_token) throw new Error(`token ${r.status} ${r.body?.error || ''}`);
  return r.body;
}
// AcceptGrant: swap the grant code for this link's tokens. false if events aren't set up (Alexa is
// told the grant failed only when they are and the swap fails).
export async function acceptGrant(linkKey, code) {
  const app = await alexaApp();
  if (!app) return true;  // events not set up: nothing to keep, linking still works
  const t = await lwa({ grant_type: 'authorization_code', code, client_id: app.clientId, client_secret: app.clientSecret });
  const v = { refresh: t.refresh_token, access: t.access_token, until: now() + (t.expires_in || 3600) - 60 };
  await store().put(`alexaev#${linkKey}`, v);
  tokenCache.set(linkKey, v);
  return true;
}
async function alexaToken(linkKey) {
  const app = await alexaApp();
  if (!app) return null;
  let v = tokenCache.get(linkKey) || await store().get(`alexaev#${linkKey}`);
  if (!v?.refresh) return null;
  if (!v.access || v.until < now()) {
    const t = await lwa({ grant_type: 'refresh_token', refresh_token: v.refresh, client_id: app.clientId, client_secret: app.clientSecret });
    v = { refresh: t.refresh_token || v.refresh, access: t.access_token, until: now() + (t.expires_in || 3600) - 60 };
    await store().put(`alexaev#${linkKey}`, v);
  }
  tokenCache.set(linkKey, v);
  return v.access;
}
export const forgetAlexa = linkKey => { tokenCache.delete(linkKey); return store().take(`alexaev#${linkKey}`).catch(() => null); };
const ALEXA_EVENTS = 'https://api.amazonalexa.com/v3/events';
async function alexaEvent(token, event) {
  const r = await http(ALEXA_EVENTS, { method: 'POST', headers: { authorization: `Bearer ${token}`, 'content-type': 'application/json' }, body: JSON.stringify(event) });
  if (r.status >= 300) throw new Error(`alexa event ${event.event?.header?.name} ${r.status}`);
}

// ---- Google: HomeGraph with the service account
let gToken = null;
async function googleToken() {
  const key = await googleKey();
  if (!key?.private_key || !key.client_email) return null;
  if (gToken && gToken.until > now()) return gToken.access;
  const b64 = o => Buffer.from(JSON.stringify(o)).toString('base64url');
  const head = b64({ alg: 'RS256', typ: 'JWT' }), t = now();
  const claims = b64({ iss: key.client_email, scope: 'https://www.googleapis.com/auth/homegraph', aud: 'https://oauth2.googleapis.com/token', iat: t, exp: t + 3600 });
  const sig = crypto.createSign('RSA-SHA256').update(`${head}.${claims}`).sign(key.private_key).toString('base64url');
  const r = await http('https://oauth2.googleapis.com/token', {
    method: 'POST', headers: { 'content-type': 'application/x-www-form-urlencoded' },
    body: new URLSearchParams({ grant_type: 'urn:ietf:params:oauth:grant-type:jwt-bearer', assertion: `${head}.${claims}.${sig}` }).toString(),
  });
  if (r.status !== 200 || !r.body?.access_token) throw new Error(`google token ${r.status}`);
  gToken = { access: r.body.access_token, until: now() + (r.body.expires_in || 3600) - 60 };
  return gToken.access;
}
async function homegraph(path, body) {
  const token = await googleToken();
  if (!token) return;
  const r = await http(`https://homegraph.googleapis.com/v1/${path}`, { method: 'POST', headers: { authorization: `Bearer ${token}`, 'content-type': 'application/json' }, body: JSON.stringify(body) });
  if (r.status === 404) return;  // that Google user unlinked: nothing to tell
  if (r.status >= 300) throw new Error(`homegraph ${path} ${r.status}`);
}

// ---- what changed, as one link sees the radio
const strip = props => JSON.stringify((props || []).map(({ timeOfSample, uncertaintyInMilliseconds, ...p }) => p));
const byId = list => new Map(list.map(x => [x.endpointId ?? x.id, x]));

// The Alexa events for one radio's change as one link sees it (exported for tests).
export function alexaChanges(rid, before, after, token) {
  const out = [], b = byId(alexa.discovery(before)), a = byId(alexa.discovery(after));
  const scope = { type: 'BearerToken', token }, msg = () => crypto.randomUUID();
  const full = id => rid + SEP + id;
  const listChanged = b.size !== a.size || [...a].some(([id, e]) => !b.has(id) || JSON.stringify(b.get(id)) !== JSON.stringify(e));
  if (listChanged) {
    const gone = [...b.keys()].filter(id => !a.has(id));
    const changed = [...a].filter(([id, e]) => !b.has(id) || JSON.stringify(b.get(id)) !== JSON.stringify(e)).map(([id, e]) => ({ ...e, endpointId: full(id) }));
    if (changed.length) out.push({ event: { header: { namespace: 'Alexa.Discovery', name: 'AddOrUpdateReport', payloadVersion: '3', messageId: msg() }, payload: { endpoints: changed, scope } } });
    if (gone.length) out.push({ event: { header: { namespace: 'Alexa.Discovery', name: 'DeleteReport', payloadVersion: '3', messageId: msg() }, payload: { endpoints: gone.map(id => ({ endpointId: full(id) })), scope } } });
  }
  for (const id of a.keys()) {
    if (M.isScene(id)) continue;
    const pb = alexa.properties(before, true, id), pa = alexa.properties(after, true, id);
    if (strip(pb) === strip(pa)) continue;
    const old = new Set(pb.map(p => JSON.stringify([p.namespace, p.name, p.instance, p.value])));
    const changed = pa.filter(p => !old.has(JSON.stringify([p.namespace, p.name, p.instance, p.value])));
    const same = pa.filter(p => !changed.includes(p));
    if (!changed.length) continue;
    out.push({
      event: { header: { namespace: 'Alexa', name: 'ChangeReport', payloadVersion: '3', messageId: msg() }, endpoint: { scope, endpointId: full(id) },
        payload: { change: { cause: { type: 'PHYSICAL_INTERACTION' }, properties: changed } } },
      context: { properties: same },
    });
  }
  return out;
}
// Google: {sync: true} when the device list changed, else the changed devices' states.
export function googleChanges(rid, before, after) {
  const b = byId(google.syncDevices(before)), a = byId(google.syncDevices(after));
  if (b.size !== a.size || [...a].some(([id, d]) => JSON.stringify(b.get(id)) !== JSON.stringify(d))) return { sync: true };
  const states = {};
  for (const id of a.keys()) {
    if (M.isScene(id)) continue;
    const sb = google.stateFor(id, before, true), sa = google.stateFor(id, after, true);
    if (JSON.stringify(sb) !== JSON.stringify(sa)) states[rid + SEP + id] = sa;
  }
  return { states };
}

// The links that can see a radio: {id (or "demo"), assistant, prof, voice}.
async function linksOf(rid) {
  if (rid === 'demo') return [{ key: 'demo', assistant: 'alexa', prof: 'demo' }, { key: 'demo', assistant: 'google', prof: 'demo' }];
  const r = await store().get(`radio#${rid}`).catch(() => null);
  return Object.entries(r?.links || {}).map(([id, e]) => ({ key: id, assistant: e.assistant, prof: e.prof, voice: e.voice }));
}

// One radio changed from `before` to `after` (its reported state). view(state, link) gives the
// state as that link sees it (its profile's scenes and moods, its voice name).
export async function radioChanged(rid, before, after, view = s => s) {
  if (!before || !after || JSON.stringify(before) === JSON.stringify(after)) return { sent: 0 };
  const links = await linksOf(rid);
  let sent = 0;
  const jobs = links.map(async l => {
    const vb = view(before, l), va = view(after, l);
    try {
      if (l.assistant === 'google') {
        if (!(await googleKey())) return;
        const ch = googleChanges(rid, vb, va), agentUserId = l.key;
        if (ch.sync) { await homegraph('devices:requestSync', { agentUserId, async: true }); sent++; }
        else if (Object.keys(ch.states).length) {
          await homegraph('devices:reportStateAndNotification', { requestId: crypto.randomUUID(), agentUserId, payload: { devices: { states: ch.states } } });
          sent++;
        }
      } else {
        const token = await alexaToken(l.key);
        if (!token) return;
        for (const ev of alexaChanges(rid, vb, va, token)) { await alexaEvent(token, ev); sent++; }
      }
    } catch (e) {
      console.log('push to', l.assistant, 'failed:', e.message);
    }
  });
  await Promise.all(jobs);
  return { sent };
}
