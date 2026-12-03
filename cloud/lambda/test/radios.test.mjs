// Many radios on one service: radios set themselves up, show codes, and links reach only the
// radios (and profiles) they were made for.
import { test, beforeEach } from 'node:test';
import assert from 'node:assert/strict';
import { useMemory } from '../store.mjs';
import * as reg from '../registry.mjs';
import * as oauth from '../oauth.mjs';
import { handler, useRadios } from '../index.mjs';
import * as M from '../model.mjs';

const CSR = '-----BEGIN CERTIFICATE REQUEST-----\nMIIBfake\n-----END CERTIFICATE REQUEST-----\n';
const REDIRECT = 'https://layla.amazon.com/api/skill/link/M2X';
const ALEXA = Buffer.from('a:as').toString('base64');
let created, sent, states;

beforeEach(() => {
  useMemory();
  reg.forgetCache();
  Object.assign(process.env, { TOKEN_SECRET: 'q'.repeat(48), TOKEN_GEN: '1', ALEXA_CLIENT_ID: 'a', ALEXA_CLIENT_SECRET: 'as',
    GOOGLE_CLIENT_ID: 'g', GOOGLE_CLIENT_SECRET: 'gs', IOT_ENDPOINT: 'x-ats.iot.us-east-2.amazonaws.com', RADIO_POLICY: 'shantyman-radios' });
  delete process.env.REVIEW_CODE;
  created = [];
  reg.useIot({ async createRadio(thing, csr) { created.push(thing); return { pem: '-----BEGIN CERTIFICATE-----\nX\n-----END CERTIFICATE-----', arn: 'arn:cert/' + thing }; } });
  sent = [];
  states = {};
  useRadios({
    read: async thing => ({ state: states[thing] || { name: thing.endsWith('a') ? 'Kitchen' : 'Shantyman', power: true, volume: 20, src: 'FM', stations: [] }, online: true }),
    publish: async (thing, msg) => { sent.push({ thing, msg }); },
  });
});

async function newRadio(ip = '1.2.3.4') {
  const r = await reg.register({ csr: CSR, fw: 'v1' }, ip);
  assert.equal(r.status, 200);
  return r.body;
}
async function codeFor(radio, prof = 'p-sam', acct = 'Sam') {
  const r = await reg.radioApi({ op: 'pair', radio: radio.radio, secret: radio.secret, acct, prof, name: prof.slice(2) });
  assert.equal(r.status, 200);
  return r.body.code;
}
async function link(codes, client = 'a') {
  const form = { client_id: client, redirect_uri: REDIRECT, state: 's', code: codes[0], code2: codes[1] || '', code3: codes[2] || '' };
  const r = await oauth.authorize('POST', {}, form, { ip: '9.9.9.9' });
  if (r.status !== 302) return r;
  const code = new URL(r.location).searchParams.get('code');
  const used = new Set();
  const told = [];
  const t = await oauth.token({ grant_type: 'authorization_code', code, redirect_uri: REDIRECT }, client === 'a' ? ALEXA : Buffer.from('g:gs').toString('base64'),
    { useOnce: async j => !used.has(j) && !!used.add(j), linked: async (id, l, who) => told.push({ id, who, radios: Object.keys(l.radios) }) });
  return { ...t.body, told, linkId: oauth.check(t.body.access_token, 'access').l };
}

test('a radio sets itself up: its own thing and certificate, a secret, and limits', async () => {
  assert.equal((await reg.register({ csr: 'nope' }, '1.1.1.1')).status, 400);
  const r = await newRadio();
  assert.match(r.radio, /^[a-z2-9]{12}$/);
  assert.equal(r.thing, `shantyman-${r.radio}`);
  assert.deepEqual(created, [r.thing]);
  assert.ok(r.secret.length >= 30 && r.cert.includes('CERTIFICATE'));
  for (let i = 0; i < reg.LIMITS.regPerIpHour; i++) await newRadio('5.5.5.5');
  assert.equal((await reg.register({ csr: CSR }, '5.5.5.5')).status, 429, 'one address can only set up a few radios an hour');
  assert.equal((await reg.radioApi({ op: 'links', radio: r.radio, secret: 'wrong' })).status, 401);
});

test('a code links one radio and profile; it works once; nothing else is needed', async () => {
  const r = await newRadio();
  const page = await oauth.authorize('GET', { client_id: 'a', redirect_uri: REDIRECT }, {});
  assert.equal(page.status, 200);
  assert.doesNotMatch(page.html, /password/i);
  const code = await codeFor(r);
  assert.match(code, /^[A-HJ-NP-Z2-9]{8}$/);
  const bad = await oauth.authorize('POST', {}, { client_id: 'a', redirect_uri: REDIRECT, code: 'ZZZZ-2222' }, { ip: '8.8.8.8' });
  assert.equal(bad.status, 401);
  const t = await link([`${code.slice(0, 4)}-${code.slice(4).toLowerCase()}`]);
  assert.ok(t.access_token);
  assert.deepEqual(t.told, [{ id: t.linkId, who: 'alexa', radios: [r.radio] }]);
  const again = await oauth.authorize('POST', {}, { client_id: 'a', redirect_uri: REDIRECT, code }, { ip: '8.8.8.8' });
  assert.equal(again.status, 401, 'a code works once');
  const links = await reg.radioApi({ op: 'links', radio: r.radio, secret: r.secret });
  assert.deepEqual(links.body.links.map(l => [l.assistant, l.acct, l.prof]), [['alexa', 'Sam', 'p-sam']]);
});

test('a wrong code uses up none of the others; several codes make one link for several radios', async () => {
  const a = await newRadio(), b = await newRadio();
  const ca = await codeFor(a), cb = await codeFor(b, 'p-kids', 'Sam');
  const r = await oauth.authorize('POST', {}, { client_id: 'a', redirect_uri: REDIRECT, code: ca, code2: 'WRNG2345' }, { ip: '7.7.7.7' });
  assert.equal(r.status, 401);
  const t = await link([ca, cb]);
  assert.deepEqual(t.told[0].radios.sort(), [a.radio, b.radio].sort());
});

test('links reach only their own radios, and carry their profile', async () => {
  const a = await newRadio(), b = await newRadio();
  const ta = await link([await codeFor(a)]);
  await codeFor(b);  // b exists but ta has no link to it
  const dir = (namespace, name, endpointId, payload = {}) => ({ directive: { header: { namespace, name, messageId: 'm', payloadVersion: '3', correlationToken: 'c' },
    endpoint: endpointId ? { endpointId, scope: { type: 'BearerToken', token: ta.access_token } } : undefined,
    payload: endpointId ? payload : { scope: { type: 'BearerToken', token: ta.access_token } } } });
  const disc = await handler(dir('Alexa.Discovery', 'Discover'));
  const ids = disc.event.payload.endpoints.map(e => e.endpointId);
  assert.ok(ids.length >= 3 && ids.every(id => id.startsWith(a.radio + ':')), 'only radio a, every id carries it');
  const off = await handler(dir('Alexa.PowerController', 'TurnOff', `${a.radio}:${M.DEVICE_ID}`));
  assert.equal(off.event.header.name, 'Response');
  assert.equal(off.event.endpoint.endpointId, `${a.radio}:${M.DEVICE_ID}`);
  const mine = sent.filter(s => s.msg.cmds);
  assert.equal(mine.length, 1);
  assert.equal(mine[0].thing, `shantyman-${a.radio}`);
  assert.equal(mine[0].msg.profile, 'p-sam');
  const other = await handler(dir('Alexa.PowerController', 'TurnOff', `${b.radio}:${M.DEVICE_ID}`));
  assert.equal(other.event.payload.type, 'NO_SUCH_ENDPOINT');
  assert.equal(sent.filter(s => s.msg.cmds).length, 1, 'nothing was sent to radio b');
  const forged = await handler(dir('Alexa.PowerController', 'TurnOff', M.DEVICE_ID));
  assert.equal(forged.event.payload.type, 'NO_SUCH_ENDPOINT', 'an id without a radio reaches nothing');
  const fav = await handler(dir('Alexa.ChannelController', 'ChangeChannel', `${a.radio}:${M.DEVICE_ID}`, { channel: { number: '3' } }));
  assert.equal(fav.event.header.name, 'Response');
  assert.deepEqual(sent.at(-1).msg.cmds.at(-1), { cmd: 'favoriteN', n: 3, profile: 'p-sam' }, 'favorite 3 of the link\'s profile');
});

test('google: one sync for all linked radios, commands split per radio, disconnect ends the link', async () => {
  const a = await newRadio(), b = await newRadio();
  const t = await link([await codeFor(a), await codeFor(b)], 'g');
  const call = async body => JSON.parse((await handler({ requestContext: { http: { method: 'POST' } }, rawPath: '/google',
    headers: { authorization: `Bearer ${t.access_token}` }, body: JSON.stringify(body) })).body);
  const sync = await call({ requestId: 'r', inputs: [{ intent: 'action.devices.SYNC' }] });
  assert.equal(sync.payload.agentUserId, t.linkId);
  assert.ok(sync.payload.devices.some(d => d.id === `${a.radio}:${M.DEVICE_ID}`) && sync.payload.devices.some(d => d.id === `${b.radio}:${M.DEVICE_ID}`));
  const ex = await call({ requestId: 'r', inputs: [{ intent: 'action.devices.EXECUTE', payload: { commands: [{
    devices: [{ id: `${a.radio}:${M.DEVICE_ID}` }, { id: `${b.radio}:${M.DEVICE_ID}` }, { id: `zzzzzzzzzzzz:${M.DEVICE_ID}` }],
    execution: [{ command: 'action.devices.commands.OnOff', params: { on: false } }] }] } }] });
  assert.deepEqual(ex.payload.commands.map(c => c.status).sort(), ['ERROR', 'SUCCESS', 'SUCCESS']);
  assert.deepEqual(sent.filter(s => s.msg.cmds).map(s => s.thing).sort(), [`shantyman-${a.radio}`, `shantyman-${b.radio}`].sort());
  await call({ requestId: 'r', inputs: [{ intent: 'action.devices.DISCONNECT' }] });
  reg.forgetCache();
  assert.equal(await oauth.verifyAccess(t.access_token), null);
  assert.deepEqual((await reg.radioApi({ op: 'links', radio: a.radio, secret: a.secret })).body.links, []);
});

test('disconnecting on the radio ends that radio\'s part; the link ends with its last radio', async () => {
  const a = await newRadio(), b = await newRadio();
  const t = await link([await codeFor(a), await codeFor(b)]);
  await reg.radioApi({ op: 'unlink', radio: a.radio, secret: a.secret, link: t.linkId });
  reg.forgetCache();
  assert.deepEqual(Object.keys((await oauth.verifyAccess(t.access_token)).radios), [b.radio]);
  await reg.radioApi({ op: 'unlink', radio: b.radio, secret: b.secret, link: t.linkId });
  reg.forgetCache();
  assert.equal(await oauth.verifyAccess(t.access_token), null);
  const refresh = await oauth.token({ grant_type: 'refresh_token', refresh_token: t.refresh_token }, ALEXA);
  assert.equal(refresh.body.error, 'invalid_grant');
});

test('the reviewers\' code links only the demo radio, and only while it is set', async () => {
  process.env.REVIEW_CODE = 'REVU2345';
  const demo = await import('../demo.mjs');
  let saved = null;
  demo.useStore({ get: async () => saved, put: async s => { saved = s; } });
  const t = await link(['revu-2345']);
  assert.ok(t.access_token && !t.linkId);
  assert.equal(await oauth.verifyAccess(t.access_token), null, 'a demo token is not a real link');
  const d = await handler({ directive: { header: { namespace: 'Alexa.Discovery', name: 'Discover', messageId: 'm', payloadVersion: '3' }, payload: { scope: { type: 'BearerToken', token: t.access_token } } } });
  assert.ok(d.event.payload.endpoints.every(e => e.endpointId.startsWith('demo:')));
  assert.ok(d.event.payload.endpoints.some(e => e.friendlyName === 'Shantyman radio'));
  assert.equal(sent.length, 0);
  delete process.env.REVIEW_CODE;
  assert.equal(await oauth.verifyAccess(t.access_token, true), null);
});

test('the link page limits tries from one address', async () => {
  for (let i = 0; i < reg.LIMITS.authPerIpHour; i++)
    await oauth.authorize('POST', {}, { client_id: 'a', redirect_uri: REDIRECT, code: 'ABCD2345' }, { ip: '6.6.6.6' });
  const r = await oauth.authorize('POST', {}, { client_id: 'a', redirect_uri: REDIRECT, code: 'ABCD2345' }, { ip: '6.6.6.6' });
  assert.equal(r.status, 429);
});

test('a link can move to another profile on its radio without linking again', async () => {
  const a = await newRadio();
  const t = await link([await codeFor(a)]);
  const r = await reg.radioApi({ op: 'reprofile', radio: a.radio, secret: a.secret, link: t.linkId, prof: 'p-kids', name: 'Kids' });
  assert.equal(r.status, 200);
  reg.forgetCache();
  assert.equal((await oauth.verifyAccess(t.access_token)).radios[a.radio].prof, 'p-kids');
  const links = (await reg.radioApi({ op: 'links', radio: a.radio, secret: a.secret })).body.links;
  assert.equal(links[0].name, 'Kids');
  const b = await newRadio();
  assert.equal((await reg.radioApi({ op: 'reprofile', radio: b.radio, secret: b.secret, link: t.linkId, prof: 'p-x', name: 'X' })).status, 404, 'only the radio the link is on');
});

test('same-named radios on one link are numbered for Alexa and Google', async () => {
  const { voiceNames } = await import('../index.mjs');
  assert.deepEqual(voiceNames(['a', 'b', 'c'], { a: 'Shantyman', b: 'shantyman', c: 'Den' }), { a: 'Shantyman', b: 'shantyman 2', c: 'Den' });
  assert.deepEqual(voiceNames(['a', 'b', 'c'], { a: 'Shantyman', b: 'Shantyman 2', c: 'Shantyman' }), { a: 'Shantyman', b: 'Shantyman 2', c: 'Shantyman 3' });
  assert.deepEqual(voiceNames(['a', 'b'], { a: 'Kitchen', b: 'Den' }), { a: 'Kitchen', b: 'Den' });
});

test('two radios both called Shantyman on one link: Alexa hears "Shantyman" and "Shantyman 2", and it sticks', async () => {
  const a = await newRadio(), b = await newRadio();
  states[`shantyman-${a.radio}`] = { name: 'Shantyman', power: true, volume: 20, src: 'FM', stations: [], moods: [{ id: 'party', name: 'Party' }] };
  states[`shantyman-${b.radio}`] = { name: 'Shantyman', power: true, volume: 20, src: 'FM', stations: [], moods: [{ id: 'party', name: 'Party' }] };
  const t = await link([await codeFor(a), await codeFor(b)]);
  const scope = { type: 'BearerToken', token: t.access_token };
  const disc = await handler({ directive: { header: { namespace: 'Alexa.Discovery', name: 'Discover', messageId: 'm', payloadVersion: '3' }, payload: { scope } } });
  const names = disc.event.payload.endpoints.map(e => e.friendlyName);
  for (const n of ['Shantyman radio', 'Shantyman 2 radio', 'Shantyman Party', 'Shantyman 2 Party']) assert.ok(names.includes(n), n);
  assert.equal(new Set(names).size, names.length, 'no two devices share a name');
  // Later requests (no rediscovery) keep the number, from the link.
  const st = await handler({ directive: { header: { namespace: 'Alexa', name: 'ReportState', messageId: 'm', payloadVersion: '3', correlationToken: 'c' },
    endpoint: { endpointId: `${b.radio}:${M.DEVICE_ID}`, scope }, payload: {} } });
  assert.equal(st.event.header.name, 'StateReport');
  assert.equal((await reg.liveLink(t.linkId)).radios[b.radio].voice, 'Shantyman 2');
  assert.equal((await reg.liveLink(t.linkId)).radios[a.radio].voice, undefined);
});
