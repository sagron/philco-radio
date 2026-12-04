import { test } from 'node:test';
import assert from 'node:assert/strict';
import * as M from '../model.mjs';
import * as alexa from '../alexa.mjs';
import * as google from '../google.mjs';
import * as oauth from '../oauth.mjs';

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
    'Alexa.ModeController:Radio.SoundProfile', 'Alexa.EqualizerController',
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
  await alexa.handle(directive('Alexa.EqualizerController', 'AdjustBands', { bands: [{ name: 'BASS', levelDirection: 'UP' }] }), d);
  assert.deepEqual(d.sent, [{ cmd: 'bass', value: 4 }]);
  d = deps();
  const eq = await alexa.handle(directive('Alexa.EqualizerController', 'SetBands', { bands: [{ name: 'TREBLE', value: -3 }] }), d);
  assert.deepEqual(d.sent, [{ cmd: 'treble', value: -3 }]);
  assert.deepEqual(eq.context.properties.find(p => p.name === 'bands').value.find(b => b.name === 'TREBLE'), { name: 'TREBLE', value: -3 });
  d = deps();
  await alexa.handle(directive('Alexa.EqualizerController', 'ResetBands', { bands: [{ name: 'BASS' }, { name: 'TREBLE' }] }), d);
  assert.deepEqual(d.sent, [{ cmd: 'bass', value: 0 }, { cmd: 'treble', value: 0 }]);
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
  assert.ok(!dev.name.nicknames.some(n => /\bradio\b/i.test(n)), 'no "radio" for Gemini to take as radio stations');
  assert.deepEqual(dev.name.nicknames, ['Shantyman', 'Shanty man', 'Shantyman console', 'Shanty man console'], 'as speech recognition writes it, and with a device word');
  assert.ok(sync.body.payload.devices.filter(x => x.type === 'action.devices.types.SCENE').every(x => x.name.nicknames.some(n => n.startsWith('Shanty man '))));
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

test('named light zones: each fitted zone is its own light, by the name its owner gave it', async () => {
  const discover = { directive: { header: { namespace: 'Alexa.Discovery', name: 'Discover', payloadVersion: '3', messageId: 'm' }, payload: { scope: { type: 'BearerToken', token: 'ok' } } } };
  const fitted = () => ({ ...S(), backN: 30, backName: 'Back-wall glow', z2N: 24, z2Name: 'Shelf', z2On: false, z2Pct: 40, z2Hex: '#00ff00',
    z3N: 1, z3Name: 'Desk lamp', z3On: true, z5N: 0, z5Name: 'Unplugged', z6N: 10, z6Name: 'Shelf', z7N: 8, z7Name: 'Drawer light' });
  const eps = (await alexa.handle(discover, deps(fitted()))).event.payload.endpoints;
  const name = id => eps.find(e => e.endpointId === id)?.friendlyName;
  assert.equal(name(M.BACK_ID), 'Shantyman back light');          // the default name keeps its old device name
  assert.equal(name('shantyman-zone-z2'), 'Shantyman shelf light');
  assert.equal(name('shantyman-zone-z3'), 'Shantyman desk lamp');  // already says what it is
  assert.equal(name('shantyman-zone-z5'), undefined);              // not fitted
  assert.equal(name('shantyman-zone-z6'), 'Shantyman shelf light 2');  // same name twice: numbered
  assert.equal(name('shantyman-zone-z7'), 'Shantyman drawer light 2'); // never the drawer's own name
  assert.equal(M.zoneName({ backN: 5, backName: 'Mantel' }, 'back'), 'Shantyman mantel light');  // renamed: follows it
  const sync = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.SYNC' }] }, 'ok', deps(fitted()));
  const g = sync.body.payload.devices.find(x => x.id === 'shantyman-zone-z2');
  assert.deepEqual(g.name.nicknames, ['Shantyman shelf light', 'Shanty man shelf light', 'shelf light']);
  assert.equal(g.type, 'action.devices.types.LIGHT');
  const at = (namespace, nm, payload = {}) => { const x = directive(namespace, nm, payload); x.directive.endpoint.endpointId = 'shantyman-zone-z2'; return x; };
  let d = deps(fitted());
  const r = await alexa.handle(at('Alexa.BrightnessController', 'SetBrightness', { brightness: 60 }), d);
  assert.deepEqual(d.sent, [{ cmd: 'zoneLight', zone: 'z2', on: true }, { cmd: 'zoneBright', zone: 'z2', value: 153 }]);
  assert.ok(r.context.properties.some(p => p.name === 'brightness' && p.value === 60));
  d = deps(fitted());
  await alexa.handle(at('Alexa.ColorController', 'SetColor', { color: { hue: 0, saturation: 1, brightness: 1 } }), d);
  assert.deepEqual(d.sent, [{ cmd: 'lightColor', zone: 'z2', hex: '#ff0000' }]);
  assert.equal(M.predict(fitted(), d.sent).z2On, true);
  d = deps(fitted());
  await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.EXECUTE', payload: { commands: [
    { devices: [{ id: 'shantyman-zone-z3' }], execution: [{ command: 'action.devices.commands.OnOff', params: { on: false } }] },
  ] } }] }, 'ok', d);
  assert.deepEqual(d.sent, [{ cmd: 'zoneLight', zone: 'z3', on: false }]);
  const q = await google.handle({ requestId: 'r', inputs: [{ intent: 'action.devices.QUERY', payload: { devices: [{ id: 'shantyman-zone-z2' }] } }] }, 'ok', deps(fitted()));
  assert.deepEqual(q.body.payload.devices['shantyman-zone-z2'], { online: true, on: false, brightness: 0, color: { spectrumRgb: 0x00ff00 } });
});

test('bad input is refused cleanly, and the link page cannot be framed', async () => {
  const { handler } = await import('../index.mjs');
  const r = await handler({ requestContext: { http: { method: 'POST' } }, rawPath: '/google', headers: {}, body: '{not json' });
  assert.equal(r.statusCode, 400);
  Object.assign(process.env, { ALEXA_CLIENT_ID: 'alexa-id', ALEXA_CLIENT_SECRET: 'se:cret', TOKEN_SECRET: 'x'.repeat(48), TOKEN_GEN: '1' });
  assert.equal((await oauth.token({ grant_type: 'refresh_token' }, Buffer.from('%E0%A4%A:zz').toString('base64'))).status, 401);
  const { useMemory } = await import('../store.mjs');
  useMemory();
  const reg = await import('../registry.mjs');
  const lid = await reg.createLink('alexa', 'alexa-id', [{ radio: 'aaaabbbbcccc', acct: 'Sam', prof: 'p1', name: 'Sam' }]);
  const code = oauth.sign({ t: 'code', c: 'alexa-id', r: 'https://layla.amazon.com/x', j: 'ab'.repeat(16), g: '1', l: lid, exp: Math.floor(Date.now() / 1000) + 60 });
  const ok = await oauth.token({ grant_type: 'authorization_code', code, redirect_uri: 'https://layla.amazon.com/x' }, Buffer.from('alexa-id:se:cret').toString('base64'), { useOnce: async () => true });
  assert.equal(ok.status, 200);  // a secret containing ':' works
  const page = await handler({ requestContext: { http: { method: 'GET' } }, rawPath: '/auth', headers: {},
    queryStringParameters: { client_id: 'alexa-id', redirect_uri: 'https://layla.amazon.com/api/skill/link/M2X', state: 's' } });
  assert.equal(page.statusCode, 200);
  assert.equal(page.headers['x-frame-options'], 'DENY');
  assert.match(page.headers['content-security-policy'], /frame-ancestors 'none'/);
});



test('moods are scenes too: a mood wins over a lighting scene with its name', async () => {
  const s = { ...S(), moods: ['Party', 'Sexy time'], scenes: ['Classic', 'Party', 'Night'] };
  assert.deepEqual(M.allScenes(s), ['Party', 'Sexy time', 'Classic', 'Night']);
  assert.deepEqual(M.sceneCmds(s, M.sceneIndexOf(s, M.sceneId(s, 0))), [{ cmd: 'mood', name: 'Party' }]);
  assert.deepEqual(M.sceneCmds(s, 'sexy time'), [{ cmd: 'mood', name: 'Sexy time' }]);
  assert.deepEqual(M.sceneCmds(s, 'Night'), [{ cmd: 'lightScene', index: 2 }]);
  assert.deepEqual(M.lightSceneCmds(s, 1), [{ cmd: 'lightScene', index: 1 }], 'the dial lights\' own setting still picks lighting scenes');
  const disc = await alexa.handle({ directive: { header: { namespace: 'Alexa.Discovery', name: 'Discover', messageId: 'm', payloadVersion: '3' },
    payload: { scope: { type: 'BearerToken', token: 't' } } } }, { verify: async () => true, getState: async () => ({ state: s, online: true }), send: async () => {} });
  const names = disc.event.payload.endpoints.map(e => e.friendlyName);
  assert.ok(names.some(n => n.endsWith('Sexy time')));
  assert.equal(names.filter(n => n.endsWith(' Party')).length, 1, 'one Party device, the mode');
});

test('scenes and moods by id, with the link profile’s own', async () => {
  const { forProfile } = await import('../index.mjs');
  const M = await import('../model.mjs');
  const state = {
    scenes: [{ id: 'classic', name: 'Classic' }, { id: 'party', name: 'Party' }],
    moods: [{ id: 'party', name: 'Party' }],
    mine: { p1: { scenes: [{ id: 's0000abcd', name: 'Reading' }], moods: [{ id: 'm00000001', name: 'Study' }] } },
    scene: 's0000abcd',
  };
  const a = forProfile(state, 'p1');
  assert.deepEqual(M.allScenes(a), ['Party', 'Study', 'Classic', 'Reading']);
  assert.equal(a.scene, 2);
  assert.deepEqual(M.sceneCmds(a, 'study'), [{ cmd: 'mood', id: 'm00000001' }]);
  assert.deepEqual(M.sceneCmds(a, 'reading'), [{ cmd: 'lightScene', id: 's0000abcd' }]);
  const b = forProfile(state, 'p2');
  assert.deepEqual(M.allScenes(b), ['Party', 'Classic']);
  assert.equal(b.scene, -1);
  assert.notEqual(M.sceneId(a, 1), M.sceneId(b, 1)); // ids, not positions
});

test('alexa never hands over a reserved word as a name (it would drop the whole radio)', async () => {
  const d = deps({ ...S(), profiles: ['Vintage', 'Music', 'Voice'], scenes: ['Classic', 'Time'] });
  const r = await alexa.handle({ directive: { header: { namespace: 'Alexa.Discovery', name: 'Discover', payloadVersion: '3', messageId: 'm' }, payload: { scope: { type: 'BearerToken', token: 'ok' } } } }, d);
  const said = [];
  const walk = v => { if (Array.isArray(v)) v.forEach(walk); else if (v && typeof v === 'object') { if (v['@type'] === 'text') said.push(v.value.text); Object.values(v).forEach(walk); } };
  walk(r.event.payload.endpoints);
  for (const ep of r.event.payload.endpoints) for (const c of ep.capabilities) for (const i of c.inputs || []) said.push(...i.friendlyNames);
  assert.ok(said.length > 20);
  for (const t of said) assert.ok(!alexa.reserved(t), t);
  assert.ok(said.includes('Music profile'));
  assert.ok(said.includes('Time mood'));  // a scene called Time, as one of the radio's moods
  assert.equal(alexa.spoken('Vintage', 'profile'), 'Vintage');
});

test('the radio is its plain name by voice ("turn on Shantyman" must not match a light), its lights "<name> …"', () => {
  assert.equal(M.radioName({ name: 'Shantyman' }), 'Shantyman');
  assert.equal(M.radioName({ name: 'Living room radio' }), 'Living room radio');
  assert.equal(M.radioName({}), 'Shantyman');
  assert.equal(M.drawerName({ name: 'Shantyman' }), 'Shantyman drawer light');
  assert.equal(M.zoneName({ name: 'Shantyman', z3N: 12, z3Name: 'Disco ball' }, 'z3'), 'Shantyman disco ball');  // not "disco ball light"
  assert.equal(alexa.discovery({ name: 'Philco' })[0].friendlyName, 'Philco');
});

test('alexa shows the lights as parts of the radio', () => {
  const eps = alexa.discovery({ ...S() });
  const lights = eps.filter(e => e.displayCategories[0] === 'LIGHT');
  assert.ok(lights.length >= 2);
  for (const l of lights) assert.deepEqual(l.relationships, { isControlledBy: [{ endpointId: M.DEVICE_ID }] });
  assert.deepEqual(eps[0].relationships.isClusterOf.map(r => r.endpointId), lights.map(l => l.endpointId));
  assert.equal(alexa.prefixed(eps[0], 'abc:').relationships.isClusterOf[0].endpointId, 'abc:' + lights[0].endpointId);
  assert.ok(eps.filter(e => e.displayCategories[0] === 'SCENE_TRIGGER').every(e => !e.relationships));
  const p = alexa.prefixed(lights[0], 'abc:');
  assert.equal(p.endpointId, 'abc:' + lights[0].endpointId);
  assert.equal(p.relationships.isControlledBy[0].endpointId, 'abc:' + M.DEVICE_ID);
});

test('google puts every device in the owner\'s room, if one is set', () => {
  const with_ = google.syncDevices({ ...S(), room: 'Living room' });
  assert.ok(with_.length >= 3 && with_.every(d => d.roomHint === 'Living room'));
  assert.ok(google.syncDevices({ ...S() }).every(d => d.roomHint === undefined));
});

test('google: scenes and moods are a mood setting of the radio, not of the dial lights', () => {
  const s = { ...S(), scenes: ['Classic', 'Night'], scene: 1, moods: ['Party'] };
  const devs = google.syncDevices(s);
  const radio = devs.find(d => d.id === M.DEVICE_ID), dial = devs.find(d => d.id === M.LIGHTS_ID);
  const mood = radio.attributes.availableModes.find(m => m.name === 'mood');
  assert.deepEqual(mood.settings.map(x => x.setting_values[0].setting_synonym[0]), ['Party', 'Classic', 'Night']);
  assert.ok(mood.settings[2].setting_values[0].setting_synonym.includes('Night mode'));
  assert.ok(!dial.attributes.availableModes.some(m => m.name === 'scene'));
  assert.equal(google.states(s, true).currentModeSettings.mood, 'm2');
  assert.deepEqual(google.commandsFor({ command: 'action.devices.commands.SetModes', params: { updateModeSettings: { mood: 'm2' } } }, s), [{ cmd: 'lightScene', index: 1 }]);
  assert.deepEqual(google.commandsFor({ command: 'action.devices.commands.SetModes', params: { updateModeSettings: { mood: 'm0' } } }, s), [{ cmd: 'mood', name: 'Party' }]);
});

test('the demo radio has the built-in scenes and moods, and a mood sets everything', async () => {
  const demo = await import('../demo.mjs');
  let saved = { ...demo.initial(), power: false, volume: 60, scene: 2, src: 'AM', khz: 780, scenes: ['Classic', 'Warm glow', 'Night'], moods: ['Evening'] };
  demo.useStore({ get: async () => saved, put: async s => { saved = s; } });
  const d = demo.deps(async () => true);
  const s = (await d.getState()).state;
  assert.equal(s.scenes.length, 17);
  assert.equal(s.moods.length, 15);
  const all = M.allScenes(s);
  assert.equal(all[0], 'Classic');                      // moods first
  assert.equal(all.filter(n => n === 'Party').length, 1);  // a mood hides the scene of the same name
  assert.ok(all.includes('Fireside') && all.includes('Bedtime'));
  await d.send(M.sceneCmds(s, all.indexOf('Dinner')));
  assert.equal(saved.power, true);
  assert.equal(saved.scene, 1);                          // Warm glow
  assert.equal(saved.profile, 1);                        // Music
  assert.equal(saved.volume, 30);
  assert.equal(saved.src, 'INTERNET');
  assert.equal(saved.station, 'Jazz');
  await d.send(M.sceneCmds(saved, M.allScenes(saved).indexOf('Bedtime')));
  assert.equal(saved.sleepMin, 30);
  assert.equal(saved.scene, 2);                          // Night
  await d.send(M.sceneCmds(saved, M.allScenes(saved).indexOf('Nightlight')));  // lights only: the radio turns off
  assert.equal(saved.power, false);
  assert.equal(saved.scene, 3);                          // Nightlight
  await d.send(M.sceneCmds(saved, M.allScenes(saved).indexOf('Classic')));
  assert.equal(saved.src, 'AM');                         // back to the dial, on the band last used
  assert.equal(saved.station, 'News Talk');
  await d.send(M.sceneCmds(saved, M.allScenes(saved).indexOf('Fireside')));  // a scene: only the lights
  assert.equal(saved.scene, 4);
  assert.equal(saved.src, 'AM');
});

test('alexa: scenes and moods are a mood mode of the radio, not of the dial lights', async () => {
  const s = { ...S(), scenes: ['Classic', 'Night'], scene: 1, moods: ['Party', 'Night'] };
  const eps = alexa.discovery(s);
  const mood = eps[0].capabilities.find(c => c.instance === 'Radio.Mood');
  const said = mood.configuration.supportedModes.map(m => m.modeResources.friendlyNames.map(f => f.value.text));
  assert.deepEqual(said.map(x => x[0]), ['Party', 'Night', 'Classic']);  // the Night mood hides the Night scene
  assert.ok(said[1].includes('Night mode'));
  const dial = eps.find(e => e.endpointId === M.LIGHTS_ID);
  assert.ok(!dial.capabilities.some(c => c.instance === 'Lights.Scene'));
  let d = deps(s);
  await alexa.handle(directive('Alexa.ModeController', 'SetMode', { mode: 'Mood.1' }, 'Radio.Mood'), d);
  assert.deepEqual(d.sent, [{ cmd: 'mood', name: 'Night' }]);
  d = deps(s);
  await alexa.handle(directive('Alexa.ModeController', 'SetMode', { mode: 'Mood.2' }, 'Radio.Mood'), d);
  assert.deepEqual(d.sent, [{ cmd: 'lightScene', index: 0 }]);
  assert.equal(alexa.properties({ ...s, moods: ['Party'] }, true).find(p => p.instance === 'Radio.Mood').value, 'Mood.2');
});

test('the TV source: offered only where a TV input is wired, and the Movie mood switches to it', async () => {
  const none = alexa.discovery({ ...S() })[0].capabilities.find(c => c.interface === 'Alexa.InputController').inputs.map(i => i.name);
  assert.ok(!none.includes('TV'));
  const tv = alexa.discovery({ ...S(), tv: true })[0].capabilities.find(c => c.interface === 'Alexa.InputController').inputs;
  assert.deepEqual(tv.find(i => i.name === 'TV').friendlyNames, ['Television']);
  assert.ok(google.syncDevice({ ...S(), tv: true }).attributes.availableInputs.some(i => i.key === 'TV'));
  assert.ok(!google.syncDevice({ ...S() }).attributes.availableInputs.some(i => i.key === 'TV'));
  assert.equal(M.sourceCmds({ ...S() }, 'TV'), null);
  assert.deepEqual(M.sourceCmds({ ...S(), power: true, tv: true }, 'TV'), [{ cmd: 'source', name: 'TV' }]);
  const demo = await import('../demo.mjs');
  let saved = { ...demo.initial(), power: false };
  demo.useStore({ get: async () => saved, put: async s => { saved = s; } });
  const d = demo.deps(async () => true), s = (await d.getState()).state;
  await d.send(M.sceneCmds(s, M.allScenes(s).indexOf('Movie')));
  assert.equal(saved.power, true);
  assert.equal(saved.src, 'TV');
  assert.equal(saved.scenes[saved.scene], 'Cinema');
  assert.equal(saved.volume, 40);
});

test('what is connected: no turntable hides Phono; a missing USB drive or library is skipped but can still be asked for', () => {
  const inputs = s => alexa.discovery(s)[0].capabilities.find(c => c.interface === 'Alexa.InputController').inputs.map(i => i.name);
  assert.ok(inputs({ ...S() }).includes('PHONO'));
  assert.ok(!inputs({ ...S(), phono: false }).includes('PHONO'));
  assert.ok(!google.syncDevice({ ...S(), phono: false }).attributes.availableInputs.some(i => i.key === 'PHONO'));
  assert.equal(M.sourceCmds({ ...S(), phono: false }, 'PHONO'), null);
  // A USB drive that wasn't found: asking by name still goes to the radio (it looks again)…
  assert.deepEqual(M.sourceCmds({ ...S(), power: true, usb: false }, 'USB'), [{ cmd: 'source', name: 'USB' }]);
  // …but stepping through inputs passes it (and the library) by.
  const step = s => google.commandsFor({ command: 'action.devices.commands.NextInput', params: {} }, s);
  assert.deepEqual(step({ ...S(), power: true, src: 'BT', usb: false, lib: false }), [{ cmd: 'source', name: 'INTERNET' }]);
  assert.deepEqual(step({ ...S(), power: true, src: 'BT' }), [{ cmd: 'source', name: 'USB' }]);
});

test('the token step needs redirect_uri back exactly as sent', async () => {
  Object.assign(process.env, { ALEXA_CLIENT_ID: 'alexa-id', ALEXA_CLIENT_SECRET: 'se:cret', TOKEN_SECRET: 'x'.repeat(48), TOKEN_GEN: '1' });
  const { useMemory } = await import('../store.mjs');
  useMemory();
  const reg = await import('../registry.mjs');
  const lid = await reg.createLink('alexa', 'alexa-id', [{ radio: 'aaaabbbbcccc', acct: 'Sam', prof: 'p1', name: 'Sam' }]);
  const mk = () => oauth.sign({ t: 'code', c: 'alexa-id', r: 'https://layla.amazon.com/x', j: 'cd'.repeat(16), g: '1', l: lid, exp: Math.floor(Date.now() / 1000) + 60 });
  const auth = Buffer.from('alexa-id:se:cret').toString('base64'), once = { useOnce: async () => true };
  assert.equal((await oauth.token({ grant_type: 'authorization_code', code: mk() }, auth, once)).status, 400, 'missing');
  assert.equal((await oauth.token({ grant_type: 'authorization_code', code: mk(), redirect_uri: 'https://evil.example/x' }, auth, once)).status, 400, 'different');
  assert.equal((await oauth.token({ grant_type: 'authorization_code', code: mk(), redirect_uri: 'https://layla.amazon.com/x' }, auth, once)).status, 200);
});
