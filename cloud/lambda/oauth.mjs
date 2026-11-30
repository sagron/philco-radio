// Account linking for Alexa and Google (OAuth 2.0 authorization-code grant), with no database:
// codes and tokens are signed with TOKEN_SECRET. Linking asks for LINK_PASSWORD, made by the
// deploy script and entered once in the Alexa or Google Home app. Raising TOKEN_GEN signs
// everyone out (both assistants then ask to link again).
import { createHmac, timingSafeEqual } from 'node:crypto';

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

export const verifyAccess = token => !!check(token, 'access');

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
const esc = t => String(t).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

// GET/POST /auth — the page Alexa or Google opens when you link the radio.
export function authorize(method, query, form) {
  const q = method === 'POST' ? form : query;
  const client = q.client_id || '', redirect = q.redirect_uri || '', state = q.state || '';
  if (!clients().some(c => c[0] === client) || !redirectAllowed(redirect))
    return { status: 400, html: page('Philco', '<div class="box"><h1>Philco</h1><p class="err">This link request isn\'t from Alexa or Google Home.</p></div>') };
  const form_ = err => page('Link Philco', `<form method="post"><h1>Philco</h1><p>Enter the link password from the deploy script to let ${client === env('GOOGLE_CLIENT_ID') ? 'Google Home' : 'Alexa'} control the radio.</p>
${err ? `<p class="err">${esc(err)}</p>` : ''}<input type="password" name="password" autocomplete="current-password" placeholder="Link password" autofocus required>
<input type="hidden" name="client_id" value="${esc(client)}"><input type="hidden" name="redirect_uri" value="${esc(redirect)}"><input type="hidden" name="state" value="${esc(state)}">
<input type="hidden" name="response_type" value="code"><button>Link the radio</button></form>`);
  if (method !== 'POST') return { status: 200, html: form_() };
  if (!env('LINK_PASSWORD') || !sameText(form.password || '', env('LINK_PASSWORD'))) return { status: 401, html: form_('That password isn\'t right.') };
  const code = sign({ t: 'code', c: client, r: redirect, g: env('TOKEN_GEN') || '1', exp: Math.floor(Date.now() / 1000) + 300 });
  const u = new URL(redirect);
  u.searchParams.set('code', code);
  if (state) u.searchParams.set('state', state);
  return { status: 302, location: u.toString() };
}

// POST /token — exchanges a code or a refresh token for an access token.
export function token(form, basicAuth) {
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
  let ok = false;
  if (form.grant_type === 'authorization_code') {
    const p = check(form.code, 'code');
    ok = !!p && p.c === id && (!form.redirect_uri || form.redirect_uri === p.r);
  } else if (form.grant_type === 'refresh_token') {
    const p = check(form.refresh_token, 'refresh');
    ok = !!p && p.c === id;
  } else return { status: 400, body: { error: 'unsupported_grant_type' } };
  if (!ok) return { status: 400, body: { error: 'invalid_grant' } };
  const g = env('TOKEN_GEN') || '1', now = Math.floor(Date.now() / 1000);
  return {
    status: 200,
    body: {
      token_type: 'Bearer',
      access_token: sign({ t: 'access', c: id, g, exp: now + 3600 }),
      refresh_token: form.grant_type === 'refresh_token' ? form.refresh_token : sign({ t: 'refresh', c: id, g }),
      expires_in: 3600,
    },
  };
}
