import { test, beforeEach } from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import { useMemory, store } from '../store.mjs';
import * as push from '../push.mjs';

const S = () => ({
  name: 'Shantyman', power: true, volume: 30, muted: false, src: 'FM', khz: 97300, station: 'WXRT', playing: false,
  profile: 1, profiles: ['Vintage', 'Music'], treble: 0, bass: 2, subOn: true, sleepMin: 0, lights: 70,
  stations: [{ n: 'WXRT', b: 'FM', k: 93100, f: 1 }], inet: [],
  dialHex: '#ff8040', fx: 'steady', drawerOn: true, drawerPct: 63, drawerHex: '#ffffff', scenes: ['Classic', 'Night'], scene: 0,
  z2N: 24, z2Name: 'Shelf', z2On: false, z2Pct: 50, z2Hex: '#00ff00',
});
const RID = 'abcdefghjkmn';
const { privateKey } = crypto.generateKeyPairSync('rsa', { modulusLength: 2048 });
const KEY = { client_email: 'sa@test.iam.gserviceaccount.com', private_key: privateKey.export({ type: 'pkcs8', format: 'pem' }) };

let calls;
function fakeHttp() {
  calls = [];
  push.useHttp(async (url, init) => {
    const body = init.headers['content-type'].includes('json') ? JSON.parse(init.body) : Object.fromEntries(new URLSearchParams(init.body));
    calls.push({ url, body, auth: init.headers.authorization });
    if (url.includes('api.amazon.com/auth/o2/token'))
      return { status: 200, body: { access_token: body.grant_type === 'refresh_token' ? 'alexa-access-2' : 'alexa-access-1', refresh_token: 'alexa-refresh', expires_in: 3600 } };
    if (url.includes('oauth2.googleapis.com/token')) return { status: 200, body: { access_token: 'g-access', expires_in: 3600 } };
    return { status: 202, body: {} };
  });
}
beforeEach(async () => {
  useMemory();
  fakeHttp();
  push.useSettings({ '/shantyman/alexa-events': { clientId: 'amzn-id', clientSecret: 'amzn-secret' }, '/shantyman/google-homegraph': KEY });
  await store().put(`radio#${RID}`, { links: { linkA: { assistant: 'alexa', prof: 'p1' }, linkG: { assistant: 'google', prof: 'p1' } } });
});

test('Alexa: one ChangeReport for the changed device, with the changed value apart from the rest', () => {
  const evs = push.alexaChanges(RID, S(), { ...S(), volume: 45 }, 'tok');
  assert.equal(evs.length, 1);
  const e = evs[0].event;
  assert.equal(e.header.name, 'ChangeReport');
  assert.equal(e.endpoint.endpointId, `${RID}:shantyman-radio`);
  assert.deepEqual(e.endpoint.scope, { type: 'BearerToken', token: 'tok' });
  assert.deepEqual(e.payload.change.properties.map(p => [p.name, p.value]), [['volume', 45]]);
  assert.ok(evs[0].context.properties.some(p => p.name === 'powerState'));
});

test('Alexa: a light turned on reports that light only; a new light updates the device list', () => {
  let evs = push.alexaChanges(RID, S(), { ...S(), z2On: true }, 't');
  assert.deepEqual(evs.map(e => [e.event.header.name, e.event.endpoint?.endpointId]), [['ChangeReport', `${RID}:shantyman-zone-z2`]]);
  evs = push.alexaChanges(RID, S(), { ...S(), z3N: 10, z3Name: 'Bar' }, 't');
  const add = evs.find(e => e.event.header.name === 'AddOrUpdateReport');
  assert.deepEqual(add.event.payload.endpoints.map(e => e.endpointId), [`${RID}:shantyman-radio`, `${RID}:shantyman-zone-z3`]);  // the radio lists its lights
  evs = push.alexaChanges(RID, S(), { ...S(), z2N: 0 }, 't');
  const del = evs.find(e => e.event.header.name === 'DeleteReport');
  assert.deepEqual(del.event.payload.endpoints, [{ endpointId: `${RID}:shantyman-zone-z2` }]);
  assert.deepEqual(push.alexaChanges(RID, S(), S(), 't'), []);
});

test('Google: changed states only; a renamed light asks for a sync', () => {
  const ch = push.googleChanges(RID, S(), { ...S(), z2On: true, z2Pct: 50 });
  assert.deepEqual(Object.keys(ch.states), [`${RID}:shantyman-zone-z2`]);
  assert.equal(ch.states[`${RID}:shantyman-zone-z2`].on, true);
  assert.deepEqual(push.googleChanges(RID, S(), { ...S(), z2Name: 'Mantel' }), { sync: true });
  assert.deepEqual(push.googleChanges(RID, S(), S()).states, {});
});

test('a shadow change reaches each linked assistant: Alexa after its grant, Google straight away', async () => {
  // no grant yet: Alexa is skipped, Google is told
  let r = await push.radioChanged(RID, S(), { ...S(), volume: 50 });
  assert.equal(r.sent, 1);
  const rs = calls.find(c => c.url.endsWith('devices:reportStateAndNotification'));
  assert.equal(rs.body.agentUserId, 'linkG');
  assert.equal(rs.auth, 'Bearer g-access');
  assert.equal(rs.body.payload.devices.states[`${RID}:shantyman-radio`].currentVolume, 50);
  // linking with Send Alexa Events: the grant code becomes this link's tokens
  fakeHttp();
  await push.acceptGrant('linkA', 'grant-code');
  assert.equal(calls[0].body.grant_type, 'authorization_code');
  assert.equal(calls[0].body.client_secret, 'amzn-secret');
  fakeHttp();
  r = await push.radioChanged(RID, S(), { ...S(), muted: true });
  assert.equal(r.sent, 2);
  const ev = calls.find(c => c.url === 'https://api.amazonalexa.com/v3/events');
  assert.equal(ev.auth, 'Bearer alexa-access-1');
  assert.equal(ev.body.event.payload.change.properties[0].name, 'muted');
});

test('an expired Alexa token is refreshed; nothing is sent when nothing changed', async () => {
  await store().put('alexaev#linkA', { refresh: 'alexa-refresh', access: 'old', until: 0 });
  push.useSettings({ '/shantyman/alexa-events': { clientId: 'amzn-id', clientSecret: 'amzn-secret' } });  // and no Google key
  await push.radioChanged(RID, S(), { ...S(), power: false });
  assert.ok(calls.some(c => c.body.grant_type === 'refresh_token'));
  assert.equal(calls.find(c => c.url.endsWith('/v3/events')).auth, 'Bearer alexa-access-2');
  assert.ok(!calls.some(c => c.url.includes('homegraph')));
  fakeHttp();
  assert.deepEqual(await push.radioChanged(RID, S(), S()), { sent: 0 });
  assert.equal(calls.length, 0);
});

test('without the settings, nothing is pushed and linking still works', async () => {
  push.useSettings({});
  assert.equal(await push.acceptGrant('linkA', 'code'), true);
  assert.deepEqual(await push.radioChanged(RID, S(), { ...S(), volume: 1 }), { sent: 0 });
  assert.equal(calls.length, 0);
});

test('a failing assistant doesn\'t stop the other', async () => {
  await store().put('alexaev#linkA', { refresh: 'r', access: 'a', until: Date.now() / 1000 + 999 });
  push.useHttp(async url => {
    if (url.includes('amazonalexa')) return { status: 500, body: {} };
    if (url.includes('oauth2.googleapis.com')) return { status: 200, body: { access_token: 'g', expires_in: 3600 } };
    return { status: 200, body: {} };
  });
  const r = await push.radioChanged(RID, S(), { ...S(), volume: 70 });
  assert.equal(r.sent, 1);  // Google got through
});

test('the shadow event: only well-formed thing names, through the handler', async () => {
  const { handler } = await import('../index.mjs');
  assert.deepEqual(await handler({ shantymanEvent: 'shadow', thing: 'someone-else', before: S(), after: S() }), { ok: false });
  const r = await handler({ shantymanEvent: 'shadow', thing: `shantyman-${RID}`, before: S(), after: { ...S(), volume: 12 } });
  assert.equal(r.ok, true);
  assert.ok(r.sent >= 1);
  // A URL request can't pose as one
  const u = await handler({ shantymanEvent: 'shadow', thing: `shantyman-${RID}`, requestContext: { http: { method: 'GET' } }, rawPath: '/nothing', headers: {} });
  assert.notEqual(u.ok, true);
});
