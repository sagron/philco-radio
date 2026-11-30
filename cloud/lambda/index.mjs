// The one Lambda function behind voice control (deployed by cloud/deploy.sh):
//   - Alexa smart home directives (invoked by the skill, by ARN)
//   - Google Home fulfillment at <function URL>/google
//   - account linking for both at <function URL>/auth and /token
// It talks to the radio through AWS IoT Core: reads the thing's shadow for the radio's state
// and publishes commands to shantyman/<thing>/cmd. Settings come from environment variables.
import * as alexa from './alexa.mjs';
import * as google from './google.mjs';
import * as oauth from './oauth.mjs';
import * as demo from './demo.mjs';
import * as pair from './pair.mjs';

const THING = process.env.THING_NAME || 'shantyman-radio';
const ONLINE_SEC = 11 * 60;  // the radio reports at least every 5 minutes

let iot;
async function client() {
  if (!iot) {
    const sdk = await import('@aws-sdk/client-iot-data-plane');
    // IoT Core may be in another region than the function (Alexa needs the function in
    // us-east-1 / eu-west-1 / us-west-2; the radio's connection can live anywhere).
    const region = process.env.IOT_REGION || (process.env.IOT_ENDPOINT || '').match(/\.iot\.([a-z0-9-]+)\.amazonaws\.com/)?.[1];
    iot = { sdk, c: new sdk.IoTDataPlaneClient({ endpoint: `https://${process.env.IOT_ENDPOINT}`, ...(region ? { region } : {}) }) };
  }
  return iot;
}

// The shadow is read for every request (state, and each assistant's link number); a short cache
// spares a second read within the same request.
let cached = null;
async function getState() {
  if (cached && Date.now() - cached.at < 2000) return cached.v;
  const v = await readShadow();
  cached = { at: Date.now(), v };
  return v;
}
async function readShadow() {
  try {
    const { sdk, c } = await client();
    const r = await c.send(new sdk.GetThingShadowCommand({ thingName: THING }));
    const doc = JSON.parse(Buffer.from(r.payload).toString());
    const state = doc.state?.reported || {};
    const ts = doc.metadata?.reported?.power?.timestamp || 0;
    return { state, online: Date.now() / 1000 - ts < ONLINE_SEC };
  } catch (e) {
    console.log('shadow read failed:', e.name || e.message);
    return { state: {}, online: false };
  }
}

async function send(cmds) {
  const { sdk, c } = await client();
  await c.send(new sdk.PublishCommand({ topic: `shantyman/${THING}/cmd`, qos: 1, payload: Buffer.from(JSON.stringify({ cmds })) }));
}

// The radio's number for each assistant's link (1 until it's disconnected the first time).
async function linkGen(who) {
  const n = Number((await getState()).state?.links?.[who]);
  return Number.isFinite(n) && n > 0 ? n : 1;
}
// Tells the radio an assistant linked, or (at most hourly per instance) that it was used, for the
// "Linked … · used …" line in its settings. Not a command: the radio handles it itself.
const lastUsed = {};
async function tellRadio(who, linked) {
  if (!linked && Date.now() - (lastUsed[who] || 0) < 3600e3) return;
  lastUsed[who] = Date.now();
  try {
    const { sdk, c } = await client();
    await c.send(new sdk.PublishCommand({ topic: `shantyman/${THING}/cmd`, qos: 1,
      payload: Buffer.from(JSON.stringify({ cmd: 'voiceLinked', who, linked: !!linked, t: Math.floor(Date.now() / 1000) })) }));
  } catch (e) { console.log('tell radio failed:', e.name || e.message); }
}
async function verify(token) {
  if (!(await oauth.verifyAccess(token, linkGen))) return false;
  const p = oauth.check(token, 'access');
  tellRadio(p.a || oauth.assistantOf(p.c), false);
  return true;
}
const deps = { verify, getState, send, version: process.env.RADIO_VERSION || '' };
// Reviewers' demo tokens get the pretend radio; everything else the real one (whose verify
// refuses demo tokens, so they can never reach it).
const demoDeps = demo.deps(token => oauth.verifyAccess(token, undefined, true));
const depsFor = token => oauth.isDemo(oauth.check(token, 'access')) ? demoDeps : deps;

function parseForm(event) {
  if (!event.body) return {};
  const raw = event.isBase64Encoded ? Buffer.from(event.body, 'base64').toString() : event.body;
  return Object.fromEntries(new URLSearchParams(raw));
}
const json = (status, body) => ({ statusCode: status, headers: { 'content-type': 'application/json', 'cache-control': 'no-store' }, body: JSON.stringify(body) });

export async function handler(event) {
  if (event.directive) {  // Alexa
    const d = event.directive;
    const out = await alexa.handle(event, depsFor(d.endpoint?.scope?.token || d.payload?.scope?.token));
    console.log('alexa', event.directive.header.namespace, event.directive.header.name, out.event?.header?.name);
    return out;
  }
  const http = event.requestContext?.http;
  if (!http) return { error: 'unknown event' };
  const path = event.rawPath || '/', method = http.method, h = event.headers || {};
  if (path === '/google' && method === 'POST') {
    const bearer = (h.authorization || '').replace(/^Bearer\s+/i, '');
    let body;
    try { body = JSON.parse(event.isBase64Encoded ? Buffer.from(event.body, 'base64').toString() : event.body || '{}'); }
    catch { return json(400, { error: 'bad_request' }); }
    const r = await google.handle(body, bearer, depsFor(bearer));
    console.log('google', body.inputs?.[0]?.intent, r.status);
    return json(r.status, r.body);
  }
  if (path === '/auth') {
    // The link code is checked against the radio's shadow as it is now (not the cached read).
    const r = await oauth.authorize(method, event.queryStringParameters || {}, parseForm(event),
      { pairCheck: async code => pair.check(code, (await readShadow()).state?.pair) });
    // The link page can't be framed by another site (it asks for the link password).
    const safe = { 'cache-control': 'no-store', 'x-frame-options': 'DENY', 'content-security-policy': "frame-ancestors 'none'; default-src 'none'; style-src 'unsafe-inline'; form-action https:", 'referrer-policy': 'no-referrer' };
    if (r.status === 302) return { statusCode: 302, headers: { location: r.location, ...safe } };
    return { statusCode: r.status, headers: { 'content-type': 'text/html; charset=utf-8', ...safe }, body: r.html };
  }
  if (path === '/token' && method === 'POST') {
    const basic = (h.authorization || '').startsWith('Basic ') ? h.authorization.slice(6) : '';
    const r = await oauth.token(parseForm(event), basic, { linkGen, linked: who => tellRadio(who, true) });
    return json(r.status, r.body);
  }
  return { statusCode: 200, headers: { 'content-type': 'text/plain' }, body: `${process.env.BRAND || 'Shantyman'} voice bridge` };
}
