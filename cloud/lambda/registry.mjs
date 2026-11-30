// Radios and their links, for the shared voice service.
//
// A radio registers itself when an admin taps "Set up voice control": it makes its own key and
// sends a certificate request (CSR); we create an AWS IoT thing "shantyman-<id>" with a
// certificate for that key and one shared policy that lets each radio use only its own topics.
// The radio also gets a secret for this service's HTTPS calls (link codes, its link list).
// An unowned radio controls nothing: Alexa or Google reach it only through a link, and a link is
// made only with a code the radio shows to its own signed-in users.
import { createHash, randomBytes, timingSafeEqual } from 'node:crypto';
import { store } from './store.mjs';

const env = k => process.env[k] || '';
const now = () => Math.floor(Date.now() / 1000);
const sha = t => createHash('sha256').update(String(t)).digest('hex');
const ABC = 'abcdefghjkmnpqrstuvwxyz23456789';  // no 0/o, 1/i/l
const randomText = (n, abc = ABC) => Array.from(randomBytes(n), b => abc[b % abc.length]).join('');
export const thingOf = id => `shantyman-${id}`;
export const validRadioId = id => /^[a-z2-9]{12}$/.test(String(id || ''));

// Link codes: 8 characters, shown as XXXX-XXXX; typed in any case, with or without the dash.
export const CODE_ABC = 'ABCDEFGHJKMNPQRSTUVWXYZ23456789';
export const normCode = c => String(c || '').toUpperCase().replace(/[^A-Z0-9]/g, '');
const CODE_SECS = 600;

// Limits: registrations per address per hour and in all per day, link codes per radio per hour.
export const LIMITS = { regPerIpHour: 5, regPerDay: 200, codesPerRadioHour: 20, authPerIpHour: 20 };
const hour = () => Math.floor(now() / 3600), day = () => Math.floor(now() / 86400);
export const rate = (key, max, secs) => store().count(`rate#${key}`, max, now() + secs);

// ---- AWS IoT (swappable for tests)
let iotImpl = null;
export function useIot(x) { iotImpl = x; }
async function iot() {
  if (iotImpl) return iotImpl;
  const sdk = await import('@aws-sdk/client-iot');
  const c = new sdk.IoTClient(env('IOT_REGION') ? { region: env('IOT_REGION') } : {});
  iotImpl = {
    async createRadio(thingName, csr) {
      await c.send(new sdk.CreateThingCommand({ thingName }));
      const cert = await c.send(new sdk.CreateCertificateFromCsrCommand({ certificateSigningRequest: csr, setAsActive: true }));
      await c.send(new sdk.AttachPolicyCommand({ policyName: env('RADIO_POLICY'), target: cert.certificateArn }));
      await c.send(new sdk.AttachThingPrincipalCommand({ thingName, principal: cert.certificateArn }));
      return { pem: cert.certificatePem, arn: cert.certificateArn };
    },
  };
  return iotImpl;
}

// POST /register {csr} → {radio, thing, endpoint, cert, secret}
export async function register(body, ip) {
  const csr = String(body?.csr || '');
  if (!/^-----BEGIN CERTIFICATE REQUEST-----[\s\S]+-----END CERTIFICATE REQUEST-----\s*$/.test(csr) || csr.length > 3000)
    return { status: 400, body: { error: 'That isn\'t a certificate request.' } };
  if (!(await rate(`reg#${ip}#${hour()}`, LIMITS.regPerIpHour, 3600)) || !(await rate(`reg#${day()}`, LIMITS.regPerDay, 86400)))
    return { status: 429, body: { error: 'Too many radios set up just now. Try again later.' } };
  const id = randomText(12), thing = thingOf(id), secret = randomBytes(24).toString('base64url');
  let cert;
  try { cert = await (await iot()).createRadio(thing, csr); }
  catch (e) { console.log('register failed:', e.name || e.message); return { status: 400, body: { error: 'AWS didn\'t accept that certificate request.' } }; }
  await store().put(`radio#${id}`, { secret: sha(secret), cert: cert.arn, created: now(), fw: String(body.fw || '').slice(0, 40), links: {} });
  return { status: 200, body: { radio: id, thing, endpoint: env('IOT_ENDPOINT'), cert: cert.pem, secret } };
}

// The radio's own HTTPS calls carry its id and secret.
async function radioFor(body) {
  if (!validRadioId(body?.radio) || typeof body.secret !== 'string') return null;
  const r = await store().get(`radio#${body.radio}`);
  if (!r) return null;
  const a = Buffer.from(sha(body.secret), 'hex'), b = Buffer.from(r.secret, 'hex');
  return a.length === b.length && timingSafeEqual(a, b) ? r : null;
}

const clean = (t, n) => String(t ?? '').replace(/[\u0000-\u001f]/g, '').slice(0, n);

// POST /radio {op, radio, secret, …}
//   pair   {acct, prof, name} → {code, exp}: a link code for one profile of one account
//   links  → {links: [{id, assistant, acct, prof, name, at}]}
//   reprofile {link, prof, name} → the link uses another profile on this radio
//   unlink {link} → this radio leaves that link (the link ends when it has no radios left)
export async function radioApi(body) {
  const r = await radioFor(body);
  if (!r) return { status: 401, body: { error: 'This radio isn\'t set up with the voice service.' } };
  const id = body.radio;
  if (/^dns-/.test(String(body.op || ''))) return (await import('./radiodns.mjs')).radioDns(id, body);  // its own internet name
  switch (body.op) {
    case 'pair': {
      const acct = clean(body.acct, 32), prof = clean(body.prof, 32), name = clean(body.name, 32);
      if (!acct || !prof) return { status: 400, body: { error: 'Pick a profile first.' } };
      if (!(await rate(`code#${id}#${hour()}`, LIMITS.codesPerRadioHour, 3600))) return { status: 429, body: { error: 'Too many codes this hour.' } };
      let code;
      for (let i = 0; i < 5 && !code; i++) {
        const c = randomText(8, CODE_ABC);
        if (await store().put(`code#${sha(c)}`, { radio: id, acct, prof, name, exp: now() + CODE_SECS }, { ifAbsent: true })) code = c;
      }
      return { status: 200, body: { code, exp: now() + CODE_SECS } };
    }
    case 'links':
      return { status: 200, body: { links: Object.entries(r.links || {}).map(([lid, l]) => ({ id: lid, ...l })) } };
    case 'reprofile': {  // the same link, another profile of the same account (the radio checked the PIN)
      const lid = String(body.link || ''), prof = clean(body.prof, 32), name = clean(body.name, 32);
      if (!/^[0-9a-f]{32}$/.test(lid) || !prof) return { status: 400, body: { error: 'Unknown link.' } };
      const cur = (r.links || {})[lid];
      if (!cur) return { status: 404, body: { error: 'That link isn\'t on this radio.' } };
      const l = await store().get(`link#${lid}`);
      if (!l || !l.radios?.[id]) return { status: 404, body: { error: 'That link isn\'t on this radio.' } };
      await store().setIn(`link#${lid}`, 'radios', id, { ...l.radios[id], prof, name });
      await store().setIn(`radio#${id}`, 'links', lid, { ...cur, prof, name });
      cache.delete(lid);
      return { status: 200, body: { ok: true } };
    }
    case 'unlink': {
      const lid = String(body.link || '');
      if (!/^[0-9a-f]{32}$/.test(lid)) return { status: 400, body: { error: 'Unknown link.' } };
      await store().dropIn(`radio#${id}`, 'links', lid);
      const l = await store().dropIn(`link#${lid}`, 'radios', id);
      if (l && !Object.keys(l.radios || {}).length) await store().patch(`link#${lid}`, { revoked: true });
      return { status: 200, body: { ok: true } };
    }
  }
  return { status: 400, body: { error: 'Unknown request.' } };
}

// For the link page: the codes someone typed → the radios and profiles they name. Each code is
// used up here (once, even if two people type it at the same moment). '' plus the list when all
// are good; otherwise the reason, and nothing is used up.
export async function redeemCodes(codes) {
  const list = [...new Set(codes.map(normCode).filter(Boolean))];
  if (!list.length) return { error: 'Type the code shown on the radio.' };
  if (list.some(c => c.length !== 8)) return { error: 'Codes have 8 letters and numbers.' };
  for (const c of list) {
    const v = await store().get(`code#${sha(c)}`);
    if (!v) return { error: `${c.slice(0, 4)}-${c.slice(4)} isn't a code a radio is showing. Codes last 10 minutes.` };
  }
  const out = [];
  for (const c of list) {
    const v = await store().take(`code#${sha(c)}`);
    if (!v) return { error: 'That code was just used. Get a new one on the radio.' };
    out.push(v);
  }
  return { radios: out };
}

// A new link for the radios behind those codes; returns its id.
export async function createLink(assistant, client, entries) {
  const id = randomBytes(16).toString('hex'), radios = {};
  for (const e of entries) radios[e.radio] = { acct: e.acct, prof: e.prof, name: e.name };
  await store().put(`link#${id}`, { assistant, client, radios, created: now(), revoked: false });
  for (const e of entries)
    await store().setIn(`radio#${e.radio}`, 'links', id, { assistant, acct: e.acct, prof: e.prof, name: e.name, at: now() });
  return id;
}

// The link a token names, if it's still live (cached briefly: a request reads it a few times).
const cache = new Map();
export async function liveLink(id) {
  if (!/^[0-9a-f]{32}$/.test(String(id || ''))) return null;
  const c = cache.get(id);
  if (c && Date.now() - c.at < 5000) return c.v;
  const v = await store().get(`link#${id}`);
  const live = v && !v.revoked && Object.keys(v.radios || {}).length ? { ...v, id } : null;
  cache.set(id, { at: Date.now(), v: live });
  return live;
}
export const forgetCache = () => cache.clear();

// The assistant said the user unlinked (Google's DISCONNECT): the link ends on every radio.
export async function endLink(id) {
  const l = await store().get(`link#${id}`);
  if (!l) return;
  for (const rid of Object.keys(l.radios || {})) await store().dropIn(`radio#${rid}`, 'links', id);
  await store().patch(`link#${id}`, { revoked: true, radios: {} });
  cache.delete(id);
}
