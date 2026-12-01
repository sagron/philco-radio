// Cloudflare DNS for the radios' own names (<radio id>.<domain>). The API token lives in AWS's
// encrypted settings store (/shantyman/cloudflare-token), never in the code or the function's
// settings; it only needs Zone → DNS → Edit (and Zone → Read) on that one domain.
//
// RADIO_DOMAIN names the domain (e.g. shantyman.app); unset, the one zone the token can see is used.
const API = 'https://api.cloudflare.com/client/v4';
let impl = null, token = null, zone = null;

export function useCloudflare(x) { impl = x; token = zone = null; }  // tests

async function getToken() {
  if (token) return token;
  const sdk = await import('@aws-sdk/client-ssm');
  const c = new sdk.SSMClient(process.env.CODES_REGION ? { region: process.env.CODES_REGION } : {});
  const r = await c.send(new sdk.GetParameterCommand({ Name: process.env.CF_TOKEN_PARAM || '/shantyman/cloudflare-token', WithDecryption: true }));
  return (token = r.Parameter.Value);
}

async function call(method, path, body) {
  if (impl) return impl(method, path, body);
  const r = await fetch(API + path, {
    method, headers: { authorization: `Bearer ${await getToken()}`, 'content-type': 'application/json' },
    body: body ? JSON.stringify(body) : undefined, signal: AbortSignal.timeout(10000),
  });
  const j = await r.json().catch(() => ({}));
  if (!j.success) throw new Error(`cloudflare ${method} ${path.split('?')[0]}: ${(j.errors || []).map(e => e.message).join('; ') || r.status}`);
  return j.result;
}

// The zone the radios' names live in: {id, name}.
export async function radioZone() {
  if (zone) return zone;
  const want = (process.env.RADIO_DOMAIN || '').toLowerCase();
  const list = await call('GET', want ? `/zones?name=${encodeURIComponent(want)}` : '/zones?per_page=5');
  if (!list?.length) throw new Error('the token sees no zone' + (want ? ` called ${want}` : ''));
  if (!want && list.length > 1) throw new Error('the token sees several zones; set RADIO_DOMAIN');
  return (zone = { id: list[0].id, name: list[0].name });
}

// Radios live in their own corner of the domain, <radio id>.r.<domain>, apart from the names we use
// for ourselves (the website, scapes., find., api. …; see cloud/README.md). The token can edit the
// whole zone, so this is the guard: the service writes and deletes only records of that shape.
const LABEL = (process.env.RADIO_SUBDOMAIN || 'r').toLowerCase();
if (!/^[a-z0-9-]{1,20}$/.test(LABEL)) throw new Error('RADIO_SUBDOMAIN must be one plain label');
export async function radioName(id) {
  if (!/^[a-z0-9]{8,40}$/.test(String(id))) throw new Error('not a radio id');
  return `${id}.${LABEL}.${(await radioZone()).name}`;
}
async function guard(name) {
  const z = await radioZone(), suffix = `.${LABEL}.${z.name}`.replace(/\./g, '\\.');
  if (!new RegExp(`^(_acme-challenge\\.)?[a-z0-9]{8,40}${suffix}$`).test(name)) throw new Error(`refusing to touch ${name}: not a radio name`);
}

async function records(type, name) {
  const z = await radioZone();
  return (await call('GET', `/zones/${z.id}/dns_records?type=${type}&name=${encodeURIComponent(name)}`)) || [];
}

// Exactly one record of this type and name, with this content (made, changed or left alone).
export async function setRecord(type, name, content, ttl = 60) {
  await guard(name);
  const z = await radioZone(), have = await records(type, name);
  const body = { type, name, content, ttl, proxied: false, comment: 'Shantyman radio (managed by the voice service)' };
  if (have.length === 1 && have[0].content === content) return;
  if (have.length === 1) { await call('PUT', `/zones/${z.id}/dns_records/${have[0].id}`, body); return; }
  for (const r of have) await call('DELETE', `/zones/${z.id}/dns_records/${r.id}`);
  await call('POST', `/zones/${z.id}/dns_records`, body);
}

export async function removeRecords(type, name) {
  await guard(name);
  const z = await radioZone();
  for (const r of await records(type, name)) await call('DELETE', `/zones/${z.id}/dns_records/${r.id}`);
}
