import { test } from 'node:test';
import assert from 'node:assert/strict';
import * as M from '../model.mjs';
import * as alexa from '../alexa.mjs';
import * as google from '../google.mjs';
import * as oauth from '../oauth.mjs';

const okPair = { pairCheck: async () => '' };  // the link code is tested on its own below
const S = () => ({
  name: 'Shantyman', power: true, volume: 30, muted: false, src: 'FM', khz: 97300, station: 'WXRT', playing: false,
  profile: 1, profiles: ['Vintage', 'Music', 'Voice', 'Late night'], treble: 0, bass: 2, subOn: true, sleepMin: 0, lights: 70,
  stations: [{ n: 'WXRT', b: 'FM', k: 93100, f: 1 }, { n: 'WBBM Newsradio', b: 'AM', k: 780, f: 1 }, { n: 'WFMT', b: 'FM', k: 98700 }],
  inet: ['BBC World Service', 'KEXP'],
  dialHex: '#ff8040', fx: 'steady', drawerOn: true, drawerPct: 63, drawerHex: '#ffffff', scenes: ['Classic', 'Warm glow', 'Night', 'Party'], scene: 0,
});

test('sources by any name', () => {
  assert.equal(M.sourceFromSpoken('bluetooth'), 'BT');
  assert.equal(M.sourceFromSpoken('AUX 1'), 'BT');
  assert.equal(M.sourceFromSpoken('record player'), 'PHONO');
  assert.equal(M.sourceFromSpoken('TUNER'), 'FM');
  assert.equal(M.sourceFromSpoken('vinyl please'), null);
});

test('channels: frequency, favorite number, station and internet names', () => {
  const s = S();
  assert.deepEqual(M.channelCmds(s, { number: '101.5' }), [{ cmd: 'tune', khz: 101500 }]);
  assert.deepEqual(M.channelCmds(s, { number: '780' }), [{ cmd: 'source', name: 'AM' }, { cmd: 'tune', khz: 780 }]);
  assert.deepEqual(M.channelCmds(s, { number: '2' }), [{ cmd: 'source', name: 'AM' }, { cmd: 'tune', khz: 780 }]);
  assert.deepEqual(M.channelCmds(s, { number: '9.58' }), [{ cmd: 'source', name: 'SW' }, { cmd: 'tune', khz: 9580 }]);
  assert.deepEqual(M.channelCmds(s, { name: 'wfmt' }), [{ cmd: 'tune', khz: 98700 }]);
  assert.deepEqual(M.channelCmds(s, { name: 'newsradio' }), [{ cmd: 'source', name: 'AM' }, { cmd: 'tune', khz: 780 }]);
  assert.deepEqual(M.channelCmds(s, { name: 'BBC world service' }), [{ cmd: 'source', name: 'INTERNET' }, { cmd: 'playInternet', i: 0 }]);
  assert.equal(M.channelCmds(s, { name: 'nothing like it' }), null);
  assert.deepEqual(M.channelCmds({ ...s, power: false }, { number: '101.5' })[0], { cmd: 'power', on: true });
});

test('volume, transport and next by source', () => {
  const s = S();
  assert.deepEqual(M.volumeCmds(s, { delta: 10 }), [{ cmd: 'volume', value: 40 }]);
  assert.deepEqual(M.volumeCmds({ ...s, muted: true }, { set: 120 }), [{ cmd: 'volume', value: 100 }, { cmd: 'mute', on: false }]);
  assert.deepEqual(M.transportCmds(s, 'pause'), [{ cmd: 'playPause' }]);       // live radio: mutes
  assert.deepEqual(M.transportCmds(s, 'play'), []);
  assert.deepEqual(M.transportCmds({ ...s, src: 'BT', playing: true }, 'next'), [{ cmd: 'track', dir: 1 }]);
  assert.deepEqual(M.transportCmds(s, 'previous'), [{ cmd: 'next', dir: -1 }]);
  assert.equal(M.transportCmds({ ...s, src: 'PHONO' }, 'next'), null);
});

test('predict follows the commands', () => {
  const n = M.predict(S(), [{ cmd: 'source', name: 'AM' }, { cmd: 'tune', khz: 780 }, { cmd: 'volume', value: 12 }]);
  assert.equal(n.src, 'AM'); assert.equal(n.station, 'WBBM Newsradio'); assert.equal(n.volume, 12);
});

// ---- Alexa
const deps = (s = S(), online = true) => {
  const sent = [];
  return { sent, verify: t => t === 'ok', getState: async () => ({ state: s, online }), send: async c => sent.push(...c) };
};
const directive = (namespace, name, payload = {}, instance) => ({
  directive: { header: { namespace, name, payloadVersion: '3', messageId: 'm', correlationToken: 'c', ...(instance ? { instance } : {}) },
    endpoint: { endpointId: M.DEVICE_ID, scope: { type: 'BearerToken', token: 'ok' } }, payload },
});

test('alexa discovery uses the radio\'s name and lists every control', async () => {
  const d = deps({ ...S(), name: 'Living room radio' });
  const r = await alexa.handle({ directive: { header: { namespace: 'Alexa.Discovery', name: 'Discover', payloadVersion: '3', messageId: 'm' }, payload: { scope: { type: 'BearerToken', token: 'ok' } } } }, d);
  const ep = r.event.payload.endpoints[0];
  assert.equal(ep.friendlyName, 'Living room radio');
  const ifs = ep.capabilities.map(c => c.interface + (c.instance ? ':' + c.instance : ''));
  for (const want of ['Alexa.PowerController', 'Alexa.Speaker', 'Alexa.InputController', 'Alexa.PlaybackController', 'Alexa.ChannelController',
    'Alexa.ModeController:Radio.SoundProfile', 'Alexa.RangeController:Radio.Bass', 'Alexa.RangeController:Radio.Treble',
    'Alexa.RangeController:Radio.SleepTimer', 'Alexa.ToggleController:Radio.Subwoofer'])
    assert.ok(ifs.includes(want), want);
  const lights = r.event.payload.endpoints.find(e => e.endpointId === M.LIGHTS_ID);
  assert.equal(lights.friendlyName, 'Living room radio dial lights');
  assert.deepEqual(lights.displayCategories, ['LIGHT']);
  const inputs = ep.capabilities.find(c => c.interface === 'Alexa.InputController').inputs;
  const all = inputs.flatMap(i => [i.name, ...i.friendlyNames].map(x => x.toLowerCase()));
  assert.equal(new Set(all).size, all.length, 'input names unique');
});

test('alexa directives send the right commands', async () => {
  let d = deps();
  await alexa.handle(directive('Alexa.InputController', 'SelectInput', { input: 'Bluetooth' }), d);
  assert.deepEqual(d.sent, [{ cmd: 'source', name: 'BT' }]);
  d = deps();
  const r = await alexa.handle(directive('Alexa.Speaker', 'SetVolume', { volume: 45 }), d);
  assert.deepEqual(d.sent, [{ cmd: 'volume', value: 45 }]);
  assert.equal(r.context.properties.find(p => p.name === 'volume').value, 45);
  d = deps();
  await alexa.handle(directive('Alexa.ChannelController', 'ChangeChannel', { channel: { number: '98.7' } }), d);
  assert.deepEqual(d.sent, [{ cmd: 'tune', khz: 98700 }]);
  d = deps();
  await alexa.handle(directive('Alexa.ModeController', 'SetMode', { mode: 'Profile.3' }, 'Radio.SoundProfile'), d);
  assert.deepEqual(d.sent, [{ cmd: 'profile', index: 3 }]);
  d = deps();
  await alexa.handle(directive('Alexa.RangeController', 'SetRangeValue', { rangeValue: 30 }, 'Radio.SleepTimer'), d);
  assert.deepEqual(d.sent, [{ cmd: 'sleep', minutes: 30 }]);
  d = deps();
  await alexa.handle(directive('Alexa.RangeController', 'AdjustRangeValue', { rangeValueDelta: 1, rangeValueDeltaDefault: true }, 'Radio.Bass'), d);
  assert.deepEqual(d.sent, [{ cmd: 'bass', value: 4 }]);
  d = deps();
  await alexa.handle(directive('Alexa.ToggleController', 'TurnOff', {}, 'Radio.Subwoofer'), d);
  assert.deepEqual(d.sent, [{ cmd: 'sub', on: false }]);
});

test('alexa errors: bad token, offline, unknown station', async () => {
  const bad = directive('Alexa.PowerController', 'TurnOn'); bad.directive.endpoint.scope.token = 'nope';
  assert.equal((await alexa.handle(bad, deps())).event.payload.type, 'INVALID_AUTHORIZATION_CREDENTIAL');
  assert.equal((await alexa.handle(directive('Alexa.PowerController', 'TurnOn'), deps(S(), false))).event.payload.type, 'ENDPOINT_UNREACHABLE');
  assert.equal((await alexa.handle(directive('Alexa.ChannelController', 'ChangeChannel', { channelMetadata: { name: 'zzz' } }), deps())).event.payload.type, 'INVALID_VALUE');
});

test('dial lights by voice: on, off, brightness (both assistants)', async () => {
  const lightDirective = (namespace, name, payload = {}) => {
    const x = directive(namespace, name, payload); x.directive.endpoint.endpointId = M.LIGHTS_ID; return x;
  };
  let d = deps();
  const r = await alexa.handle(lightDirective('Alexa.PowerController', 'TurnOff'), d);
  assert.deepEqual(d.sent, [{ cmd: 'brightness', value: 0 }]);
  assert.equal(r.context.properties.find(p => p.name === 'powerState').value, 'OFF');
  d = deps({ ...S(), lights: 0 });
  await alexa.handle(lightDirective('Alexa.PowerController', 'TurnOn'), d);
  assert.deepEqual(d.sent, [{ cmd: 'brightness', value: 179 }]);
  d = deps();
  await alexa.handle(lightDirective('Alexa.BrightnessController', 'SetBrightness', { brightness: 50 }), d);
  assert.deepEqual(d.sent, [{ cmd: 'brightness', value: 128 }]);
  d = deps();
  const g = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.EXECUTE', payload: { commands: [
    { devices: [{ id: M.LIGHTS_ID }], execution: [{ command: 'action.devices.commands.BrightnessAbsolute', params: { brightness: 20 } }] },
    { devices: [{ id: M.LIGHTS_ID }], execution: [{ command: 'action.devices.commands.OnOff', params: { on: false } }] }] } }] }, 'ok', d);
  assert.deepEqual(d.sent, [{ cmd: 'brightness', value: 51 }, { cmd: 'brightness', value: 0 }]);
  assert.equal(g.body.payload.commands[1].states.on, false);
  const sync = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.SYNC' }] }, 'ok', d);
  assert.equal(sync.body.payload.devices[1].type, 'action.devices.types.LIGHT');
  assert.equal(sync.body.payload.devices[1].name.name, 'Shantyman dial lights');
});

test('all lights: colors, temperature, effects, drawer, scenes', async () => {
  const at = (id, namespace, name, payload = {}, instance) => {
    const x = directive(namespace, name, payload, instance); x.directive.endpoint.endpointId = id; return x;
  };
  let d = deps();
  await alexa.handle(at(M.LIGHTS_ID, 'Alexa.ColorController', 'SetColor', { color: { hue: 240, saturation: 1, brightness: 1 } }), d);
  assert.deepEqual(d.sent, [{ cmd: 'lightColor', zone: 'dial', hex: '#0000ff' }]);
  d = deps();
  await alexa.handle(at(M.DRAWER_ID, 'Alexa.ColorTemperatureController', 'SetColorTemperature', { colorTemperatureInKelvin: 2700 }), d);
  assert.deepEqual(d.sent, [{ cmd: 'lightColor', zone: 'drawer', kelvin: 2700 }]);
  d = deps();
  await alexa.handle(at(M.LIGHTS_ID, 'Alexa.ModeController', 'SetMode', { mode: 'Effect.flicker' }, 'Lights.Effect'), d);
  assert.deepEqual(d.sent, [{ cmd: 'lightFx', fx: 'flicker' }]);
  d = deps();
  await alexa.handle(at(M.DRAWER_ID, 'Alexa.PowerController', 'TurnOff'), d);
  assert.deepEqual(d.sent, [{ cmd: 'drawerLight', on: false }]);
  d = deps();
  const sc = await alexa.handle(at(M.sceneId(S(), 2), 'Alexa.SceneController', 'Activate'), d);
  assert.deepEqual(d.sent, [{ cmd: 'lightScene', index: 2 }]);
  assert.equal(sc.event.header.name, 'ActivationStarted');
  const disc = await alexa.handle({ directive: { header: { namespace: 'Alexa.Discovery', name: 'Discover', payloadVersion: '3', messageId: 'm' }, payload: { scope: { type: 'BearerToken', token: 'ok' } } } }, deps());
  const eps = disc.event.payload.endpoints;
  assert.ok(eps.some(e => e.friendlyName === 'Shantyman drawer light'));
  assert.ok(eps.some(e => e.friendlyName === 'Shantyman Night' && e.displayCategories[0] === 'SCENE_TRIGGER'));
  // Google
  d = deps();
  const g = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.EXECUTE', payload: { commands: [
    { devices: [{ id: M.LIGHTS_ID }], execution: [{ command: 'action.devices.commands.ColorAbsolute', params: { color: { spectrumRGB: 16711680 } } }] },
    { devices: [{ id: M.LIGHTS_ID }], execution: [{ command: 'action.devices.commands.SetModes', params: { updateModeSettings: { effect: 'twinkle' } } }] },
    { devices: [{ id: M.DRAWER_ID }], execution: [{ command: 'action.devices.commands.BrightnessAbsolute', params: { brightness: 40 } }] },
    { devices: [{ id: M.sceneId(S(), 3) }], execution: [{ command: 'action.devices.commands.ActivateScene', params: { deactivate: false } }] },
  ] } }] }, 'ok', d);
  assert.deepEqual(d.sent, [{ cmd: 'lightColor', zone: 'dial', hex: '#ff0000' }, { cmd: 'lightFx', fx: 'twinkle' },
    { cmd: 'drawerLight', on: true }, { cmd: 'drawerBright', value: 102 }, { cmd: 'lightScene', index: 3 }]);
  assert.ok(g.body.payload.commands.every(c => c.status === 'SUCCESS'));
  const sync = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.SYNC' }] }, 'ok', deps());
  const types = sync.body.payload.devices.map(x => x.type);
  assert.equal(types.filter(t => t === 'action.devices.types.SCENE').length, 4);
  assert.equal(types.filter(t => t === 'action.devices.types.LIGHT').length, 2);
  const q = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.QUERY', payload: { devices: [{ id: M.LIGHTS_ID }, { id: M.DRAWER_ID }] } }] }, 'ok', deps());
  assert.equal(q.body.payload.devices[M.LIGHTS_ID].color.spectrumRgb, 0xff8040);
  assert.equal(q.body.payload.devices[M.DRAWER_ID].on, true);
  assert.equal(M.hsbToHex(30, 1, 1), '#ff8000');
  // A scene removed on the radio: its old device must not switch on a different scene.
  const nightId = M.sceneId(S(), 2);
  const fewer = { ...S(), scenes: ['Classic', 'Party'] };
  d = deps(fewer);
  const gone = await alexa.handle(at(nightId, 'Alexa.SceneController', 'Activate'), d);
  assert.deepEqual(d.sent, []);
  assert.equal(gone.event.payload.type, 'NO_SUCH_ENDPOINT');
  const reordered = { ...S(), scenes: ['Night', 'Classic'] };
  d = deps(reordered);
  await alexa.handle(at(nightId, 'Alexa.SceneController', 'Activate'), d);
  assert.deepEqual(d.sent, [{ cmd: 'lightScene', index: 0 }]);
});

// ---- Google
test('google sync, query and execute', async () => {
  const d = deps();
  const sync = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.SYNC' }] }, 'ok', d);
  const dev = sync.body.payload.devices[0];
  assert.equal(dev.type, 'action.devices.types.SPEAKER');
  assert.equal(dev.name.name, 'Shantyman');
  assert.ok(dev.attributes.availableChannels.some(c => c.number === '98.7'));
  const q = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.QUERY' }] }, 'ok', d);
  assert.equal(q.body.payload.devices[M.DEVICE_ID].currentVolume, 30);
  const ex = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.EXECUTE', payload: { commands: [{ devices: [{ id: M.DEVICE_ID }], execution: [
    { command: 'action.devices.commands.SetInput', params: { newInput: 'PHONO' } },
    { command: 'action.devices.commands.volumeRelative', params: { relativeSteps: -2 } },
    { command: 'action.devices.commands.TimerStart', params: { timerTimeSec: 1800 } },
    { command: 'action.devices.commands.selectChannel', params: { channelName: 'KEXP' } },
  ] }] } }] }, 'ok', d);
  assert.deepEqual(d.sent, [{ cmd: 'source', name: 'PHONO' }, { cmd: 'volume', value: 20 }, { cmd: 'sleep', minutes: 30 },
    { cmd: 'source', name: 'INTERNET' }, { cmd: 'playInternet', i: 1 }]);
  assert.ok(ex.body.payload.commands.every(c => c.status === 'SUCCESS'));
  assert.equal((await google.handle({ requestId: 'r', inputs: [] }, 'bad', d)).status, 401);
});

// ---- account linking
test('oauth: link, token, refresh, and only Amazon/Google redirects', async () => {
  Object.assign(process.env, { TOKEN_SECRET: 'x'.repeat(32), LINK_PASSWORD: 'pw-123456', GOOGLE_CLIENT_ID: 'g', GOOGLE_CLIENT_SECRET: 'gs', ALEXA_CLIENT_ID: 'a', ALEXA_CLIENT_SECRET: 'as', TOKEN_GEN: '1' });
  const redirect = 'https://oauth-redirect.googleusercontent.com/r/proj';
  assert.equal((await oauth.authorize('GET', { client_id: 'g', redirect_uri: 'https://evil.example/cb' }, {}, okPair)).status, 400);
  assert.equal((await oauth.authorize('POST', {}, { client_id: 'g', redirect_uri: redirect, password: 'wrong' }, okPair)).status, 401);
  const ok = (await oauth.authorize('POST', {}, { client_id: 'g', redirect_uri: redirect, state: 'st', password: 'pw-123456' }, okPair));
  assert.equal(ok.status, 302);
  const code = new URL(ok.location).searchParams.get('code');
  const used = new Set(), once = async id => !used.has(id) && !!used.add(id);  // stands in for DynamoDB
  assert.equal((await oauth.token({ grant_type: 'authorization_code', code, client_id: 'g', client_secret: 'nope' }, '', { useOnce: once })).status, 401);
  assert.equal((await oauth.token({ grant_type: 'authorization_code', code, client_id: 'a', client_secret: 'as' }, '', { useOnce: once })).status, 400);  // other client's code
  const t = await oauth.token({ grant_type: 'authorization_code', code, redirect_uri: redirect }, Buffer.from('g:gs').toString('base64'), { useOnce: once });
  assert.equal(t.status, 200);
  // The same code a second time is refused.
  assert.equal((await oauth.token({ grant_type: 'authorization_code', code, redirect_uri: redirect }, Buffer.from('g:gs').toString('base64'), { useOnce: once })).body.error, 'invalid_grant');
  // A code without a one-time id (made before this change), or with no store configured, isn't accepted.
  const old = oauth.sign({ t: 'code', c: 'g', r: redirect, g: '1', exp: Math.floor(Date.now() / 1000) + 60 });
  assert.equal((await oauth.token({ grant_type: 'authorization_code', code: old }, Buffer.from('g:gs').toString('base64'), { useOnce: once })).status, 400);
  delete process.env.CODES_TABLE;
  assert.equal(await oauth.useCodeOnce('0'.repeat(32), 1), false);
  assert.ok(await oauth.verifyAccess(t.body.access_token));
  assert.ok(!(await oauth.verifyAccess(t.body.refresh_token)));
  const r = await oauth.token({ grant_type: 'refresh_token', refresh_token: t.body.refresh_token, client_id: 'g', client_secret: 'gs' });
  assert.ok(await oauth.verifyAccess(r.body.access_token));
  // Disconnecting Google in the radio's settings (its link number goes 1 → 2) ends Google's tokens, not Alexa's.
  const gens = { alexa: 1, google: 2 }, gen = async w => gens[w];
  assert.ok(!(await oauth.verifyAccess(t.body.access_token, gen)));
  assert.equal((await oauth.token({ grant_type: 'refresh_token', refresh_token: t.body.refresh_token, client_id: 'g', client_secret: 'gs' }, '', { linkGen: gen })).body.error, 'invalid_grant');
  const alexaTok = oauth.sign({ t: 'access', c: 'a', a: 'alexa', v: 1, g: '1', exp: Math.floor(Date.now() / 1000) + 60 });
  assert.ok(await oauth.verifyAccess(alexaTok, gen));
  // Linking Google again gives tokens under the new number, and tells the radio.
  const told = [];
  const ok2 = (await oauth.authorize('POST', {}, { client_id: 'g', redirect_uri: redirect, password: 'pw-123456' }, okPair));
  const t2 = await oauth.token({ grant_type: 'authorization_code', code: new URL(ok2.location).searchParams.get('code') }, Buffer.from('g:gs').toString('base64'), { useOnce: once, linkGen: gen, linked: async w => told.push(w) });
  assert.ok(await oauth.verifyAccess(t2.body.access_token, gen));
  assert.deepEqual(told, ['google']);
  process.env.TOKEN_GEN = '2';
  assert.ok(!(await oauth.verifyAccess(t.body.access_token)), 'raising TOKEN_GEN signs everyone out');
  assert.ok(oauth.redirectAllowed('https://layla.amazon.com/api/skill/link/M2X'));
  assert.ok(oauth.redirectAllowed('https://pitangui.amazon.com/api/skill/link/M2X'));
  assert.ok(oauth.redirectAllowed('https://alexa.amazon.co.jp/api/skill/link/M2X'));
  assert.ok(oauth.redirectAllowed('https://oauth-redirect.googleusercontent.com/r/shantyman-123'));
  assert.ok(!oauth.redirectAllowed('https://www.amazon.com/gp/redirect?to=https://evil.example'));
  assert.ok(!oauth.redirectAllowed('https://layla.amazon.com/somewhere/else'));
  assert.ok(!oauth.redirectAllowed('https://evil@layla.amazon.com/api/skill/link/M2X'));
  assert.ok(!oauth.redirectAllowed('http://layla.amazon.com/api/skill/link/M2X'));
});

test('back-wall glow: offered only once fitted, then on/off, brightness, color by voice', async () => {
  const at = (id, namespace, name, payload = {}) => {
    const x = directive(namespace, name, payload); x.directive.endpoint.endpointId = id; return x;
  };
  const discover = { directive: { header: { namespace: 'Alexa.Discovery', name: 'Discover', payloadVersion: '3', messageId: 'm' }, payload: { scope: { type: 'BearerToken', token: 'ok' } } } };
  // not fitted: no back light device anywhere
  let eps = (await alexa.handle(discover, deps())).event.payload.endpoints;
  assert.ok(!eps.some(e => e.endpointId === M.BACK_ID));
  let sync = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.SYNC' }] }, 'ok', deps());
  assert.ok(!sync.body.payload.devices.some(x => x.id === M.BACK_ID));
  // fitted (30 LEDs), currently off as in Classic
  const fitted = () => ({ ...S(), backN: 30, backOn: false, backPct: 47, backHex: '#ffb060' });
  eps = (await alexa.handle(discover, deps(fitted()))).event.payload.endpoints;
  assert.ok(eps.some(e => e.endpointId === M.BACK_ID && e.friendlyName === 'Shantyman back light' && e.displayCategories[0] === 'LIGHT'));
  sync = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.SYNC' }] }, 'ok', deps(fitted()));
  assert.equal(sync.body.payload.devices.find(x => x.id === M.BACK_ID).name.name, 'Shantyman back light');
  let d = deps(fitted());
  const on = await alexa.handle(at(M.BACK_ID, 'Alexa.PowerController', 'TurnOn'), d);
  assert.deepEqual(d.sent, [{ cmd: 'backLight', on: true }]);
  assert.ok(on.context.properties.some(p => p.name === 'powerState' && p.value === 'ON'));
  d = deps(fitted());
  await alexa.handle(at(M.BACK_ID, 'Alexa.BrightnessController', 'SetBrightness', { brightness: 30 }), d);
  assert.deepEqual(d.sent, [{ cmd: 'backLight', on: true }, { cmd: 'backBright', value: 77 }]);
  d = deps(fitted());
  await alexa.handle(at(M.BACK_ID, 'Alexa.ColorController', 'SetColor', { color: { hue: 270, saturation: 1, brightness: 1 } }), d);
  assert.deepEqual(d.sent, [{ cmd: 'lightColor', zone: 'back', hex: '#8000ff' }]);
  d = deps(fitted());
  await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.EXECUTE', payload: { commands: [
    { devices: [{ id: M.BACK_ID }], execution: [{ command: 'action.devices.commands.OnOff', params: { on: false } }] },
  ] } }] }, 'ok', d);
  assert.deepEqual(d.sent, [{ cmd: 'backLight', on: false }]);
  const q = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.QUERY', payload: { devices: [{ id: M.BACK_ID }] } }] }, 'ok', deps(fitted()));
  assert.deepEqual(q.body.payload.devices[M.BACK_ID], { online: true, on: false, brightness: 0, color: { spectrumRgb: 0xffb060 } });
});

test('floor glow: offered only once fitted, then on/off, brightness, color by voice', async () => {
  const discover = { directive: { header: { namespace: 'Alexa.Discovery', name: 'Discover', payloadVersion: '3', messageId: 'm' }, payload: { scope: { type: 'BearerToken', token: 'ok' } } } };
  let eps = (await alexa.handle(discover, deps({ ...S(), backN: 78 }))).event.payload.endpoints;
  assert.ok(eps.some(e => e.endpointId === M.BACK_ID) && !eps.some(e => e.endpointId === M.FLOOR_ID));
  const fitted = () => ({ ...S(), floorN: 40, floorOn: true, floorPct: 35, floorHex: '#ff8000' });
  eps = (await alexa.handle(discover, deps(fitted()))).event.payload.endpoints;
  assert.ok(eps.some(e => e.endpointId === M.FLOOR_ID && e.friendlyName === 'Shantyman floor light'));
  const sync = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.SYNC' }] }, 'ok', deps(fitted()));
  assert.ok(sync.body.payload.devices.some(x => x.id === M.FLOOR_ID));
  const at = (namespace, name, payload = {}) => { const x = directive(namespace, name, payload); x.directive.endpoint.endpointId = M.FLOOR_ID; return x; };
  let d = deps(fitted());
  await alexa.handle(at('Alexa.BrightnessController', 'SetBrightness', { brightness: 20 }), d);
  assert.deepEqual(d.sent, [{ cmd: 'floorLight', on: true }, { cmd: 'floorBright', value: 51 }]);
  d = deps(fitted());
  await alexa.handle(at('Alexa.ColorTemperatureController', 'SetColorTemperature', { colorTemperatureInKelvin: 2200 }), d);
  assert.deepEqual(d.sent, [{ cmd: 'lightColor', zone: 'floor', kelvin: 2200 }]);
  d = deps(fitted());
  await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.EXECUTE', payload: { commands: [
    { devices: [{ id: M.FLOOR_ID }], execution: [{ command: 'action.devices.commands.OnOff', params: { on: false } }] },
  ] } }] }, 'ok', d);
  assert.deepEqual(d.sent, [{ cmd: 'floorLight', on: false }]);
  assert.equal(M.predict(fitted(), [{ cmd: 'floorLight', on: false }]).floorOn, false);
});

test('bad input is refused cleanly, and the link page cannot be framed', async () => {
  const { handler } = await import('../index.mjs');
  const r = await handler({ requestContext: { http: { method: 'POST' } }, rawPath: '/google', headers: {}, body: '{not json' });
  assert.equal(r.statusCode, 400);
  Object.assign(process.env, { ALEXA_CLIENT_ID: 'alexa-id', ALEXA_CLIENT_SECRET: 'se:cret', TOKEN_SECRET: 'x'.repeat(48), TOKEN_GEN: '1' });
  assert.equal((await oauth.token({ grant_type: 'refresh_token' }, Buffer.from('%E0%A4%A:zz').toString('base64'))).status, 401);
  const code = oauth.sign({ t: 'code', c: 'alexa-id', r: 'https://layla.amazon.com/x', j: 'ab'.repeat(16), g: '1', exp: Math.floor(Date.now() / 1000) + 60 });
  const ok = await oauth.token({ grant_type: 'authorization_code', code }, Buffer.from('alexa-id:se:cret').toString('base64'), { useOnce: async () => true });
  assert.equal(ok.status, 200);  // a secret containing ':' works
  const page = await handler({ requestContext: { http: { method: 'GET' } }, rawPath: '/auth', headers: {},
    queryStringParameters: { client_id: 'alexa-id', redirect_uri: 'https://layla.amazon.com/api/skill/link/M2X', state: 's' } });
  assert.equal(page.statusCode, 200);
  assert.equal(page.headers['x-frame-options'], 'DENY');
  assert.match(page.headers['content-security-policy'], /frame-ancestors 'none'/);
});

test('review password links only the demo radio, which never reaches the real one', async () => {
  const demo = await import('../demo.mjs');
  Object.assign(process.env, { TOKEN_SECRET: 'y'.repeat(32), LINK_PASSWORD: 'pw-123456', REVIEW_PASSWORD: 'review-7890', ALEXA_CLIENT_ID: 'a', ALEXA_CLIENT_SECRET: 'as', TOKEN_GEN: '1' });
  let saved = null;
  demo.useStore({ get: async () => saved, put: async s => { saved = s; } });
  const redirect = 'https://layla.amazon.com/api/skill/link/M2X';
  const ok = (await oauth.authorize('POST', {}, { client_id: 'a', redirect_uri: redirect, password: 'review-7890' }, okPair));
  assert.equal(ok.status, 302);
  const used = new Set(), once = async id => !used.has(id) && !!used.add(id), told = [];
  const t = await oauth.token({ grant_type: 'authorization_code', code: new URL(ok.location).searchParams.get('code') }, Buffer.from('a:as').toString('base64'),
    { useOnce: once, linkGen: async () => 5, linked: async w => told.push(w) });
  assert.equal(t.status, 200);
  assert.deepEqual(told, [], 'the real radio is not told about a reviewer link');
  const tok = t.body.access_token;
  assert.ok(!(await oauth.verifyAccess(tok, async () => 1)), 'the real radio refuses a demo token');
  assert.ok(await oauth.verifyAccess(tok, undefined, true));
  // A real token can't use the demo radio either.
  const real = oauth.sign({ t: 'access', c: 'a', a: 'alexa', v: 1, g: '1', exp: Math.floor(Date.now() / 1000) + 60 });
  assert.ok(!(await oauth.verifyAccess(real, undefined, true)));
  // The demo radio answers discovery and remembers a change.
  const deps = demo.deps(x => oauth.verifyAccess(x, undefined, true));
  const dir = (namespace, name, payload = {}, endpointId) => ({ directive: { header: { namespace, name, messageId: 'm', payloadVersion: '3', correlationToken: 'c' },
    endpoint: endpointId ? { endpointId, scope: { type: 'BearerToken', token: tok } } : undefined, payload: endpointId ? payload : { scope: { type: 'BearerToken', token: tok } } } });
  const disc = await alexa.handle(dir('Alexa.Discovery', 'Discover'), deps);
  assert.ok(disc.event.payload.endpoints.some(e => e.friendlyName === 'Living Room Radio'));
  await alexa.handle(dir('Alexa.PowerController', 'TurnOff', {}, M.DEVICE_ID), deps);
  assert.equal(saved.power, false);
  // Refresh keeps it a demo link; removing REVIEW_PASSWORD ends every demo link.
  const r = await oauth.token({ grant_type: 'refresh_token', refresh_token: t.body.refresh_token, client_id: 'a', client_secret: 'as' });
  assert.ok(await oauth.verifyAccess(r.body.access_token, undefined, true));
  delete process.env.REVIEW_PASSWORD;
  assert.ok(!(await oauth.verifyAccess(tok, undefined, true)));
  assert.equal((await oauth.token({ grant_type: 'refresh_token', refresh_token: t.body.refresh_token, client_id: 'a', client_secret: 'as' })).body.error, 'invalid_grant');
  assert.equal((await oauth.authorize('POST', {}, { client_id: 'a', redirect_uri: redirect, password: 'review-7890' }, okPair)).status, 401);
});

test('link code: needed with the password, once, 5 tries, and expires', async () => {
  const pair = await import('../pair.mjs');
  Object.assign(process.env, { TOKEN_SECRET: 'z'.repeat(32), LINK_PASSWORD: 'pw-123456', ALEXA_CLIENT_ID: 'a', ALEXA_CLIENT_SECRET: 'as', TOKEN_GEN: '1' });
  delete process.env.REVIEW_PASSWORD;
  const tries = {}, used = new Set();
  pair.useStore({ tryOnce: async h => (tries[h] = (tries[h] || 0) + 1) <= pair.MAX_TRIES, useOnce: async h => !used.has(h) && !!used.add(h) });
  const now = Math.floor(Date.now() / 1000);
  let shadow = { h: pair.hash('K7PX4MQ9'), exp: now + 600 };
  const opts = { pairCheck: code => pair.check(code, shadow) };
  const redirect = 'https://layla.amazon.com/api/skill/link/M2X';
  const post = (password, code) => oauth.authorize('POST', {}, { client_id: 'a', redirect_uri: redirect, password, code }, opts);
  assert.equal((await post('pw-123456', '')).status, 401, 'password alone is not enough');
  assert.equal((await post('pw-123456', 'AAAA2222')).status, 401);
  assert.equal((await post('wrong', 'K7PX4MQ9')).status, 401, 'code alone is not enough');
  assert.equal((await post('pw-123456', 'k7px-4mq9')).status, 302, 'typed in any case, with a dash');
  assert.match((await post('pw-123456', 'K7PX4MQ9')).html, /already used/);
  assert.equal((await oauth.authorize('POST', {}, { client_id: 'a', redirect_uri: redirect, password: 'pw-123456', code: 'K7PX4MQ9' })).status, 401, 'no code check, no link');
  // A fresh code: five tries use it up, even when the fifth is right.
  shadow = { h: pair.hash('M3Q8TZ5W'), exp: now + 600 };
  for (let i = 0; i < 4; i++) await post('pw-123456', 'WRONG222');
  assert.equal((await post('pw-123456', 'M3Q8TZ5W')).status, 302, 'the fifth try still counts');
  shadow = { h: pair.hash('R9VN6HC2'), exp: now + 600 };
  for (let i = 0; i < 5; i++) await post('pw-123456', 'WRONG222');
  assert.match((await post('pw-123456', 'R9VN6HC2')).html, /Too many tries/);
  // Expired, or no code made.
  shadow = { h: pair.hash('D4GJ7KS3'), exp: now - 1 };
  assert.match((await post('pw-123456', 'D4GJ7KS3')).html, /Get a link code/);
  shadow = undefined;
  assert.match((await post('pw-123456', 'D4GJ7KS3')).html, /Get a link code/);
});
