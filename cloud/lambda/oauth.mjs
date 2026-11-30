// Account linking for Alexa and Google (OAuth 2.0 authorization-code grant). Codes and tokens are
// signed with TOKEN_SECRET; each code also carries a random id that can be exchanged only once
// (a small DynamoDB table, CODES_TABLE, remembers the used ones until they'd have expired
// anyway). Linking asks for LINK_PASSWORD, made by the deploy script and entered once in the
// Alexa or Google Home app. Raising TOKEN_GEN signs everyone out (both assistants then ask to
// link again). REVIEW_PASSWORD, when set, links to the pretend demo radio instead (demo.mjs), for
// Amazon's and Google's certification reviewers; those codes and tokens carry d:1. BRAND names the
// service on the link page (default "Shantyman").
import { createHmac, randomBytes, timingSafeEqual } from 'node:crypto';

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

// Each assistant's link has a number the radio keeps (its shadow's "links"); "Disconnect" in the
// radio's settings raises it, and every token made under the old number stops working. Tokens
// made before numbers existed count as 1.
// A demo token only works while REVIEW_PASSWORD is set, and only on the demo radio: the real
// radio's checks (demo: false) refuse it, and the demo's (demo: true) refuse real tokens.
export const isDemo = p => !!p?.d;
export async function verifyAccess(token, linkGen = async () => 1, demo = false) {
  const p = check(token, 'access');
  if (!p || isDemo(p) !== demo) return false;
  if (demo) return !!env('REVIEW_PASSWORD');
  return (p.v ?? 1) === await linkGen(p.a || assistantOf(p.c));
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

const page = (title, inner) => `<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>${title}</title><style>body{font:16px system-ui,sans-serif;background:#1c120b;color:#f2e6c9;display:grid;place-items:center;min-height:100vh;margin:0}
form,div.box{background:#2a1a10;border:1px solid #4a3322;border-radius:14px;padding:24px;width:min(90vw,360px)}h1{font:italic 28px Georgia,serif;color:#e8a33c;margin:0 0 8px}
input,button{width:100%;box-sizing:border-box;font:inherit;padding:12px;border-radius:10px;border:1px solid #4a3322;margin-top:10px}input{background:#1c120b;color:#f2e6c9}
button{background:#e8a33c;color:#241509;border:0;font-weight:600}p{color:#a8987a}.err{color:#ff9a7a}</style></head><body>${inner}</body></html>`;
const brand = () => esc(env('BRAND') || 'Shantyman');
const esc = t => String(t).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

// GET/POST /auth — the page Alexa or Google opens when you link the radio. Linking the real radio
// takes the link password AND a link code from the radio's settings (opts.pairCheck(code) → '' when
// right, else the reason; see pair.mjs). Without a pairCheck nothing real can be linked.
export async function authorize(method, query, form, opts = {}) {
  const q = method === 'POST' ? form : query;
  const client = q.client_id || '', redirect = q.redirect_uri || '', state = q.state || '';
  if (!clients().some(c => c[0] === client) || !redirectAllowed(redirect))
    return { status: 400, html: page(brand(), `<div class="box"><h1>${brand()}</h1><p class="err">This link request isn't from Alexa or Google Home.</p></div>`) };
  const form_ = err => page(`Link ${brand()}`, `<form method="post"><h1>${brand()}</h1><p>Enter your link password to let ${client === env('GOOGLE_CLIENT_ID') ? 'Google Home' : 'Alexa'} control the radio.</p>
${err ? `<p class="err">${esc(err)}</p>` : ''}<input type="password" name="password" autocomplete="current-password" placeholder="Link password" autofocus required>
<input name="code" autocomplete="off" autocapitalize="characters" spellcheck="false" maxlength="12" placeholder="Link code from the radio's settings">
<input type="hidden" name="client_id" value="${esc(client)}"><input type="hidden" name="redirect_uri" value="${esc(redirect)}"><input type="hidden" name="state" value="${esc(state)}">
<input type="hidden" name="response_type" value="code"><button>Link the radio</button></form>`);
  if (method !== 'POST') return { status: 200, html: form_() };
  const pw = form.password || '';
  const real = !!env('LINK_PASSWORD') && sameText(pw, env('LINK_PASSWORD'));
  const demo = !real && !!env('REVIEW_PASSWORD') && sameText(pw, env('REVIEW_PASSWORD'));
  if (!real && !demo) return { status: 401, html: form_('That password isn\'t right.') };
  if (real) {
    const why = opts.pairCheck ? await opts.pairCheck(form.code || '') : 'Linking is not set up.';
    if (why) return { status: 401, html: form_(why) };
  }
  const code = sign({ t: 'code', c: client, r: redirect, j: randomBytes(16).toString('hex'), g: env('TOKEN_GEN') || '1', exp: Math.floor(Date.now() / 1000) + 300, ...(demo ? { d: 1 } : {}) });
  const u = new URL(redirect);
  u.searchParams.set('code', code);
  if (state) u.searchParams.set('state', state);
  return { status: 302, location: u.toString() };
}

// Marks a code as used; true only the first time. The default keeps used ids in DynamoDB
// (CODES_TABLE, with a TTL on "exp"); without a table no code is accepted.
let db;
export async function useCodeOnce(id, exp) {
  const table = env('CODES_TABLE');
  if (!table || !/^[0-9a-f]{32}$/.test(id || '')) return false;
  const sdk = await import('@aws-sdk/client-dynamodb');
  db ||= new sdk.DynamoDBClient(env('CODES_REGION') ? { region: env('CODES_REGION') } : {});  // the table can be in another region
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
//   opts.useOnce(id, exp) → first use?   opts.linkGen(assistant) → the radio's number for it
//   opts.linked(assistant) → tells the radio a new link was made
export async function token(form, basicAuth, opts = {}) {
  const useOnce = opts.useOnce || useCodeOnce, linkGen = opts.linkGen || (async () => 1);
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
  let ok = false, demo = false;
  if (form.grant_type === 'authorization_code') {
    const p = check(form.code, 'code');
    demo = isDemo(p);
    // Checked in full first, then spent: a second exchange of the same code gets invalid_grant.
    ok = !!p && p.c === id && (!form.redirect_uri || form.redirect_uri === p.r) && !!p.j && (!demo || !!env('REVIEW_PASSWORD')) && await useOnce(p.j, p.exp);
  } else if (form.grant_type === 'refresh_token') {
    const p = check(form.refresh_token, 'refresh');
    demo = isDemo(p);
    ok = !!p && p.c === id && (demo ? !!env('REVIEW_PASSWORD')
      : (p.v ?? 1) === await linkGen(who));  // disconnected in the radio's settings: link again
  } else return { status: 400, body: { error: 'unsupported_grant_type' } };
  if (!ok) return { status: 400, body: { error: 'invalid_grant' } };
  const g = env('TOKEN_GEN') || '1', now = Math.floor(Date.now() / 1000), v = demo ? 1 : await linkGen(who);
  const d = demo ? { d: 1 } : {};
  if (form.grant_type === 'authorization_code' && !demo && opts.linked) await opts.linked(who).catch(() => {});
  return {
    status: 200,
    body: {
      token_type: 'Bearer',
      access_token: sign({ t: 'access', c: id, a: who, v, g, exp: now + 3600, ...d }),
      refresh_token: form.grant_type === 'refresh_token' ? form.refresh_token : sign({ t: 'refresh', c: id, a: who, v, g, ...d }),
      expires_in: 3600,
    },
  };
}
