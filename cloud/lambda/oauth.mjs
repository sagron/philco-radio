// Account linking for Alexa and Google (OAuth 2.0 authorization-code grant), TV-style: the link
// page asks for the code a radio shows to its own signed-in users, and nothing else. Each code
// names one radio and one profile; several codes can be typed at once, so one Amazon or Google
// account can control several radios (Alexa allows one link per skill per account).
//
// Codes and tokens are signed with TOKEN_SECRET and name the link they belong to (registry.mjs).
// Each authorization code also carries a random id that can be exchanged only once. Raising
// TOKEN_GEN signs everyone out. REVIEW_CODE, when set, is a code that links the pretend demo
// radio (demo.mjs) for Amazon's and Google's certification reviewers; those tokens carry d:1 and
// can never reach a real radio. BRAND names the service on the link page (default "Shantyman").
import { createHmac, randomBytes, timingSafeEqual } from 'node:crypto';
import * as reg from './registry.mjs';

const b64 = b => Buffer.from(b).toString('base64url');
const env = k => process.env[k] || '';

export function sign(payload, secret = env('TOKEN_SECRET')) {
  const body = b64(JSON.stringify(payload));
  return `${body}.${b64(createHmac('sha256', secret).update(body).digest())}`;
}

export function check(token, type, secret = env('TOKEN_SECRET')) {
  if (!token || typeof token !== 'string' || !secret) return null;
  const [body, sig] = token.split('.');
  if (!body || !sig) return null;
  const want = createHmac('sha256', secret).update(body).digest();
  const got = Buffer.from(sig, 'base64url');
  if (got.length !== want.length || !timingSafeEqual(got, want)) return null;
  let p;
  try { p = JSON.parse(Buffer.from(body, 'base64url').toString()); } catch { return null; }
  if (p.t !== type || String(p.g ?? '1') !== (env('TOKEN_GEN') || '1')) return null;
  if (p.exp && p.exp < Date.now() / 1000) return null;
  return p;
}

// Which assistant a client id belongs to.
export const assistantOf = clientId => clientId && clientId === env('GOOGLE_CLIENT_ID') ? 'google' : 'alexa';

// The demo radio's link: reviewers only, and only while REVIEW_CODE is set.
export const DEMO_LINK = { radios: { demo: { acct: 'Reviewer', prof: 'demo', name: 'Reviewer' } } };
export const isDemo = p => !!p?.d;

// The live link behind an access token, or null. Demo tokens and real ones never cross.
export async function verifyAccess(token, demo = false) {
  const p = check(token, 'access');
  if (!p || isDemo(p) !== demo) return null;
  if (demo) return env('REVIEW_CODE') ? DEMO_LINK : null;
  return reg.liveLink(p.l);
}

const sameText = (a, b) => {
  const x = Buffer.from(String(a)), y = Buffer.from(String(b));
  return x.length === y.length && timingSafeEqual(x, y);
};

function clients() {
  return [[env('ALEXA_CLIENT_ID'), env('ALEXA_CLIENT_SECRET')], [env('GOOGLE_CLIENT_ID'), env('GOOGLE_CLIENT_SECRET')]].filter(c => c[0]);
}

// Only Amazon's and Google's own account-linking pages may receive a code: the exact hosts and
// paths they use, not any page on their domains (one with an open redirect could pass it on).
export function redirectAllowed(uri) {
  try {
    const u = new URL(uri);
    if (u.protocol !== 'https:' || u.username || u.password || u.port) return false;
    const h = u.hostname;
    if (['pitangui.amazon.com', 'layla.amazon.com', 'alexa.amazon.co.jp'].includes(h)) return u.pathname.startsWith('/api/skill/link/');
    if (['oauth-redirect.googleusercontent.com', 'oauth-redirect-sandbox.googleusercontent.com'].includes(h)) return u.pathname.startsWith('/r/');
    return false;
  } catch { return false; }
}

export const page = (title, inner) => `<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>${title}</title><style>body{font:16px system-ui,sans-serif;background:#1c120b;color:#f2e6c9;display:grid;place-items:center;min-height:100vh;margin:0}
form,div.box{background:#2a1a10;border:1px solid #4a3322;border-radius:14px;padding:24px;width:min(90vw,360px)}h1{font:italic 28px Georgia,serif;color:#e8a33c;margin:0 0 8px}
input,button{width:100%;box-sizing:border-box;font:inherit;padding:12px;border-radius:10px;border:1px solid #4a3322;margin-top:10px}input{background:#1c120b;color:#f2e6c9}
input.code{font:600 22px ui-monospace,monospace;letter-spacing:.15em;text-align:center;text-transform:uppercase}
button{background:#e8a33c;color:#241509;border:0;font-weight:600}p{color:#a8987a}.err{color:#ff9a7a}details{margin-top:12px;color:#a8987a}
summary{cursor:pointer}footer{margin-top:14px;text-align:center;font-size:13px;color:#a8987a}footer a{color:#a8987a}</style></head>
<body><div>${inner}<footer>© 2026 ${esc(process.env.PUBLISHER || 'The Software Nexus')} · <a href="https://shantyman.app/privacy">Privacy</a></footer></div></body></html>`;
export const esc = t => String(t).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const brand = () => esc(env('BRAND') || 'Shantyman');

// GET/POST /auth — the page Alexa or Google opens when you link. opts.ip limits tries per address.
export async function authorize(method, query, form, opts = {}) {
  const q = method === 'POST' ? form : query;
  const client = q.client_id || '', redirect = q.redirect_uri || '', state = q.state || '';
  if (!clients().some(c => c[0] === client) || !redirectAllowed(redirect))
    return { status: 400, html: page(brand(), `<div class="box"><h1>${brand()}</h1><p class="err">This link request isn't from Alexa or Google Home.</p></div>`) };
  const who = client === env('GOOGLE_CLIENT_ID') ? 'Google Home' : 'Alexa';
  const form_ = (err, typed = []) => page(`Link ${brand()}`, `<form method="post"><h1>${brand()}</h1>
<p>On the radio, open <b>Settings → Alexa &amp; Google</b> and tap <b>Get a code</b>. Type it here to let ${who} control that radio.</p>
${err ? `<p class="err">${esc(err)}</p>` : ''}<input class="code" name="code" value="${esc(typed[0] || '')}" autocomplete="off" autocapitalize="characters" spellcheck="false" maxlength="12" placeholder="XXXX-XXXX" autofocus required>
<details${typed[1] || typed[2] ? ' open' : ''}><summary>Add another radio</summary>
<input class="code" name="code2" value="${esc(typed[1] || '')}" autocomplete="off" autocapitalize="characters" spellcheck="false" maxlength="12" placeholder="XXXX-XXXX">
<input class="code" name="code3" value="${esc(typed[2] || '')}" autocomplete="off" autocapitalize="characters" spellcheck="false" maxlength="12" placeholder="XXXX-XXXX"></details>
<input type="hidden" name="client_id" value="${esc(client)}"><input type="hidden" name="redirect_uri" value="${esc(redirect)}"><input type="hidden" name="state" value="${esc(state)}">
<input type="hidden" name="response_type" value="code"><button>Link</button></form>`);
  if (method !== 'POST') return { status: 200, html: form_() };
  const typed = [form.code, form.code2, form.code3].map(c => String(c || '').slice(0, 12));
  if (!(await reg.rate(`auth#${opts.ip || '?'}#${Math.floor(Date.now() / 3600e3)}`, reg.LIMITS.authPerIpHour, 3600)))
    return { status: 429, html: form_('Too many tries from here. Try again in an hour.', typed) };
  const exp = Math.floor(Date.now() / 1000) + 300, j = randomBytes(16).toString('hex'), g = env('TOKEN_GEN') || '1';
  const done = extra => {
    const u = new URL(redirect);
    u.searchParams.set('code', sign({ t: 'code', c: client, r: redirect, j, g, exp, ...extra }));
    if (state) u.searchParams.set('state', state);
    return { status: 302, location: u.toString() };
  };
  // The reviewers' code (only on its own) links the demo radio.
  if (env('REVIEW_CODE') && sameText(reg.normCode(typed[0]), reg.normCode(env('REVIEW_CODE'))) && !typed[1] && !typed[2]) return done({ d: 1 });
  const r = await reg.redeemCodes(typed);
  if (r.error) return { status: 401, html: form_(r.error, typed) };
  const link = await reg.createLink(assistantOf(client), client, r.radios);
  return done({ l: link });
}

// Marks an authorization code as used; true only the first time (the codes table, TTL "exp").
let db;
export async function useCodeOnce(id, exp) {
  const table = env('CODES_TABLE');
  if (!table || !/^[0-9a-f]{32}$/.test(id || '')) return false;
  const sdk = await import('@aws-sdk/client-dynamodb');
  db ||= new sdk.DynamoDBClient(env('CODES_REGION') ? { region: env('CODES_REGION') } : {});
  try {
    await db.send(new sdk.PutItemCommand({
      TableName: table,
      Item: { jti: { S: id }, exp: { N: String(Math.floor(exp) + 3600) } },
      ConditionExpression: 'attribute_not_exists(jti)',
    }));
    return true;
  } catch (e) {
    if (e.name !== 'ConditionalCheckFailedException') console.log('code store failed:', e.name || e.message);
    return false;
  }
}

// POST /token — exchanges a code (once) or a refresh token for an access token.
//   opts.useOnce(id, exp) → first use?   opts.linked(linkId, link, assistant) → tell the radios
export async function token(form, basicAuth, opts = {}) {
  const useOnce = opts.useOnce || useCodeOnce;
  let id = form.client_id || '', secret = form.client_secret || '';
  if (basicAuth) {
    const raw = Buffer.from(basicAuth, 'base64').toString(), i = raw.indexOf(':');
    try {
      id = decodeURIComponent(i < 0 ? raw : raw.slice(0, i));
      secret = decodeURIComponent(i < 0 ? '' : raw.slice(i + 1));
    } catch { return { status: 401, body: { error: 'invalid_client' } }; }
  }
  const c = clients().find(x => x[0] === id);
  if (!c || !sameText(secret, c[1])) return { status: 401, body: { error: 'invalid_client' } };
  const who = assistantOf(id);
  let p;
  if (form.grant_type === 'authorization_code') {
    p = check(form.code, 'code');
    // Checked in full first, then spent: a second exchange of the same code gets invalid_grant.
    if (!p || p.c !== id || (form.redirect_uri && form.redirect_uri !== p.r) || !p.j) p = null;
    else if (isDemo(p) ? !env('REVIEW_CODE') : !(await reg.liveLink(p.l))) p = null;
    else if (!(await useOnce(p.j, p.exp))) p = null;
  } else if (form.grant_type === 'refresh_token') {
    p = check(form.refresh_token, 'refresh');
    if (!p || p.c !== id) p = null;
    else if (isDemo(p) ? !env('REVIEW_CODE') : !(await reg.liveLink(p.l))) p = null;  // disconnected on the radio: link again
  } else return { status: 400, body: { error: 'unsupported_grant_type' } };
  if (!p) return { status: 400, body: { error: 'invalid_grant' } };
  const g = env('TOKEN_GEN') || '1', now = Math.floor(Date.now() / 1000);
  const ids = isDemo(p) ? { d: 1 } : { l: p.l };
  if (form.grant_type === 'authorization_code' && !isDemo(p) && opts.linked)
    await opts.linked(p.l, await reg.liveLink(p.l), who).catch(() => {});
  return {
    status: 200,
    body: {
      token_type: 'Bearer',
      access_token: sign({ t: 'access', c: id, a: who, g, exp: now + 3600, ...ids }),
      refresh_token: form.grant_type === 'refresh_token' ? form.refresh_token : sign({ t: 'refresh', c: id, a: who, g, ...ids }),
      expires_in: 3600,
    },
  };
}
