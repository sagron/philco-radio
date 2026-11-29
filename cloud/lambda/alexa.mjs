// Alexa smart home skill (payload version 3). Two devices: the dial lights (a light: on/off and
// brightness), and the radio, as a speaker with power,
// volume/mute, inputs (sources), play/pause/next/previous, channels (stations by frequency,
// name or favorite number), sound profile, bass, treble, sleep timer and subwoofer.
import { randomUUID } from 'node:crypto';
import * as M from './model.mjs';

const text = (t, locale = 'en-US') => ({ '@type': 'text', value: { text: t, locale } });
const names = (...list) => ({ friendlyNames: list.map(t => text(t)) });

function capabilities(s) {
  const iface = (name, props, extra = {}) => ({
    type: 'AlexaInterface', interface: name, version: '3',
    ...(props ? { properties: { supported: props.map(p => ({ name: p })), proactivelyReported: false, retrievable: true } } : {}),
    ...extra,
  });
  const range = (instance, label, min, max, step, words, unit) => iface('Alexa.RangeController', ['rangeValue'], {
    instance,
    capabilityResources: names(label, ...words),
    configuration: { supportedRange: { minimumValue: min, maximumValue: max, precision: step }, ...(unit ? { unitOfMeasure: unit } : {}) },
  });
  const profiles = s.profiles?.length ? s.profiles : ['Vintage', 'Music', 'Voice', 'Late night'];
  return [
    iface('Alexa'),
    iface('Alexa.PowerController', ['powerState']),
    iface('Alexa.Speaker', ['volume', 'muted']),
    iface('Alexa.InputController', ['input'], {
      inputs: M.SOURCES.map(x => ({ name: x.alexa, friendlyNames: x.names.filter(n => n.toUpperCase() !== x.alexa) })),
    }),
    iface('Alexa.PlaybackController', null, { supportedOperations: ['Play', 'Pause', 'Stop', 'Next', 'Previous'] }),
    iface('Alexa.ChannelController', ['channel']),
    iface('Alexa.ModeController', ['mode'], {
      instance: 'Radio.SoundProfile',
      capabilityResources: names('sound profile', 'profile', 'sound'),
      configuration: {
        ordered: false,
        supportedModes: profiles.map((p, i) => ({ value: `Profile.${i}`, modeResources: names(p) })),
      },
    }),
    range('Radio.Bass', 'bass', -10, 10, 1, []),
    range('Radio.Treble', 'treble', -10, 10, 1, []),
    range('Radio.SleepTimer', 'sleep timer', 0, 180, 5, ['sleep']),
    iface('Alexa.ToggleController', ['toggleState'], { instance: 'Radio.Subwoofer', capabilityResources: names('subwoofer', 'sub') }),
    iface('Alexa.EndpointHealth', ['connectivity']),
  ];
}

function lightCapabilities() {
  const iface = (name, props) => ({ type: 'AlexaInterface', interface: name, version: '3',
    ...(props ? { properties: { supported: props.map(p => ({ name: p })), proactivelyReported: false, retrievable: true } } : {}) });
  return [iface('Alexa'), iface('Alexa.PowerController', ['powerState']), iface('Alexa.BrightnessController', ['brightness']), iface('Alexa.EndpointHealth', ['connectivity'])];
}

export function discovery(s) {
  return [{
    endpointId: M.DEVICE_ID,
    manufacturerName: 'Philco (refit)',
    friendlyName: M.displayName(s),
    description: '1946 Philco 46-1209 radio-phonograph',
    displayCategories: ['SPEAKER'],
    capabilities: capabilities(s),
  }, {
    endpointId: M.LIGHTS_ID,
    manufacturerName: 'Philco (refit)',
    friendlyName: M.lightsName(s),
    description: 'The lights behind the Philco\'s dial',
    displayCategories: ['LIGHT'],
    capabilities: lightCapabilities(),
  }];
}

function properties(s, online, endpointId = M.DEVICE_ID) {
  const t = new Date().toISOString(), p = (namespace, name, value, instance) => ({
    namespace, name, value, timeOfSample: t, uncertaintyInMilliseconds: 500, ...(instance ? { instance } : {}),
  });
  if (endpointId === M.LIGHTS_ID) return [
    p('Alexa.EndpointHealth', 'connectivity', { value: online ? 'OK' : 'UNREACHABLE' }),
    p('Alexa.PowerController', 'powerState', M.lightsOn(s) ? 'ON' : 'OFF'),
    p('Alexa.BrightnessController', 'brightness', s.lights ?? 70),
  ];
  const src = M.SOURCES.find(x => x.code === s.src);
  return [
    p('Alexa.EndpointHealth', 'connectivity', { value: online ? 'OK' : 'UNREACHABLE' }),
    p('Alexa.PowerController', 'powerState', s.power ? 'ON' : 'OFF'),
    p('Alexa.Speaker', 'volume', s.volume ?? 0),
    p('Alexa.Speaker', 'muted', !!s.muted),
    ...(src ? [p('Alexa.InputController', 'input', src.alexa)] : []),
    p('Alexa.ChannelController', 'channel', { number: M.freqLabel(s.src, s.khz) || '0', callSign: s.station || '', affiliateCallSign: '' }),
    p('Alexa.ModeController', 'mode', `Profile.${s.profile ?? 0}`, 'Radio.SoundProfile'),
    p('Alexa.RangeController', 'rangeValue', s.bass ?? 0, 'Radio.Bass'),
    p('Alexa.RangeController', 'rangeValue', s.treble ?? 0, 'Radio.Treble'),
    p('Alexa.RangeController', 'rangeValue', s.sleepMin ?? 0, 'Radio.SleepTimer'),
    p('Alexa.ToggleController', 'toggleState', s.subOn === false ? 'OFF' : 'ON', 'Radio.Subwoofer'),
  ];
}

// directive → radio commands (null = not understood; [] = nothing to do)
export function commandsFor(d, s) {
  const { namespace: ns, name } = d.header, p = d.payload || {}, inst = d.header.instance;
  if (d.endpoint?.endpointId === M.LIGHTS_ID) {
    if (ns === 'Alexa.PowerController') return M.lightsPowerCmds(s, name === 'TurnOn');
    if (ns === 'Alexa.BrightnessController') {
      if (name === 'SetBrightness') return M.lightsCmds(p.brightness);
      if (name === 'AdjustBrightness') return M.lightsCmds((s.lights ?? 70) + p.brightnessDelta);
    }
    return null;
  }
  switch (ns) {
    case 'Alexa.PowerController': return M.powerCmds(name === 'TurnOn');
    case 'Alexa.Speaker':
      if (name === 'SetVolume') return M.volumeCmds(s, { set: p.volume });
      if (name === 'AdjustVolume') return M.volumeCmds(s, { delta: p.volumeDefault ? Math.sign(p.volume) * 5 : p.volume });
      if (name === 'SetMute') return M.volumeCmds(s, { mute: p.mute });
      return null;
    case 'Alexa.InputController': {
      const code = M.sourceFromSpoken(p.input);
      return code ? M.sourceCmds(s, code) : null;
    }
    case 'Alexa.PlaybackController': return M.transportCmds(s, name.toLowerCase());
    case 'Alexa.ChannelController':
      if (name === 'ChangeChannel') {
        const ch = p.channel || {}, meta = p.channelMetadata || {};
        return M.channelCmds(s, { number: ch.number, name: meta.name || ch.callSign || ch.affiliateCallSign });
      }
      if (name === 'SkipChannels') return M.stepCmds(s, Math.sign(p.channelCount || 1));
      return null;
    case 'Alexa.ModeController':
      if (inst === 'Radio.SoundProfile' && name === 'SetMode') return M.profileCmds(s, parseInt(String(p.mode).split('.')[1], 10));
      return null;
    case 'Alexa.ToggleController':
      if (inst === 'Radio.Subwoofer') return M.subCmds(name === 'TurnOn');
      return null;
    case 'Alexa.RangeController': {
      const cur = { 'Radio.Bass': s.bass ?? 0, 'Radio.Treble': s.treble ?? 0, 'Radio.SleepTimer': s.sleepMin ?? 0 }[inst];
      if (cur === undefined) return null;
      const step = { 'Radio.Bass': 2, 'Radio.Treble': 2, 'Radio.SleepTimer': 15 }[inst];
      const v = name === 'SetRangeValue' ? p.rangeValue
        : name === 'AdjustRangeValue' ? cur + (p.rangeValueDeltaDefault ? Math.sign(p.rangeValueDelta) * step : p.rangeValueDelta) : undefined;
      if (v === undefined) return null;
      if (inst === 'Radio.Bass') return M.toneCmds('bass', v);
      if (inst === 'Radio.Treble') return M.toneCmds('treble', v);
      return M.sleepCmds(v);
    }
  }
  return null;
}

const header = (d, namespace, name) => ({
  namespace, name, payloadVersion: '3', messageId: randomUUID(),
  ...(d.header.correlationToken ? { correlationToken: d.header.correlationToken } : {}),
});
const endpointOf = d => ({ ...(d.endpoint?.scope ? { scope: d.endpoint.scope } : {}), endpointId: d.endpoint?.endpointId || M.DEVICE_ID });
const error = (d, type, message) => ({ event: { header: header(d, 'Alexa', 'ErrorResponse'), endpoint: endpointOf(d), payload: { type, message } } });

// deps: {verify(token) → bool, getState() → {state, online}, send(cmds)}
export async function handle(event, deps) {
  const d = event.directive, { namespace: ns, name } = d.header;
  if (ns === 'Alexa.Authorization' && name === 'AcceptGrant')
    return { event: { header: header(d, 'Alexa.Authorization', 'AcceptGrant.Response'), payload: {} } };
  const token = d.endpoint?.scope?.token || d.payload?.scope?.token;
  if (!deps.verify(token)) return error(d, 'INVALID_AUTHORIZATION_CREDENTIAL', 'Link the skill again.');
  const { state: s, online } = await deps.getState();
  if (ns === 'Alexa.Discovery' && name === 'Discover')
    return { event: { header: header(d, 'Alexa.Discovery', 'Discover.Response'), payload: { endpoints: discovery(s) } } };
  if (ns === 'Alexa' && name === 'ReportState')
    return { event: { header: header(d, 'Alexa', 'StateReport'), endpoint: endpointOf(d), payload: {} }, context: { properties: properties(s, online, d.endpoint?.endpointId) } };
  if (!online) return error(d, 'ENDPOINT_UNREACHABLE', 'The radio is offline.');
  const cmds = commandsFor({ ...d, header: { ...d.header } }, s);
  if (cmds === null) {
    if (ns === 'Alexa.ChannelController') return error(d, 'INVALID_VALUE', 'No station like that on the radio.');
    if (ns === 'Alexa.PlaybackController' && s.src === 'PHONO') return error(d, 'NOT_SUPPORTED_IN_CURRENT_MODE', 'A record has no next track.');
    return error(d, 'INVALID_DIRECTIVE', `Not supported: ${ns}.${name}`);
  }
  if (cmds.length) await deps.send(cmds);
  return { event: { header: header(d, 'Alexa', 'Response'), endpoint: endpointOf(d), payload: {} }, context: { properties: properties(M.predict(s, cmds), true, d.endpoint?.endpointId) } };
}
