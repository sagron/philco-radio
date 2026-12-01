// Alexa smart home skill (payload version 3). Devices: the dial lights, the drawer light and (once fitted) the back-wall and floor glows (on/off,
// brightness, color, color temperature; the dial also effect and scene), one scene device per
// lighting scene ("Alexa, turn on Shantyman Night"), and the radio, as a speaker with power,
// volume/mute, inputs (sources), play/pause/next/previous, channels (stations by frequency,
// name or favorite number), sound profile, bass and treble (the equalizer), sleep timer and subwoofer.
import { randomUUID } from 'node:crypto';
import * as M from './model.mjs';

const text = (t, locale = 'en-US') => ({ '@type': 'text', value: { text: t, locale } });
// Alexa drops a whole device from discovery, without saying why, if any of its friendly names is
// one of its reserved words (Amazon's "resources and assets" page). A sound profile called "Music"
// was enough to lose the radio, so every name we hand over goes through spoken().
const RESERVED = new Set(['alarm', 'alarms', 'all alarms', 'away mode', 'bass', 'camera', 'date', 'date today', 'day',
  'do not disturb', 'drop in', 'music', 'night light', 'notification', 'playing', 'sleep sounds', 'time', 'timer',
  'today in music', 'treble', 'volume', 'way f. m.']);
export const reserved = t => RESERVED.has(String(t).trim().toLowerCase().replace(/\s+/g, ' '));
// A name Alexa will take: a reserved one gets the kind added ("Music" → "Music profile").
export const spoken = (t, kind) => (reserved(t) ? `${String(t).trim()} ${kind}` : t);
const names = (...list) => ({ friendlyNames: list.filter(t => !reserved(t)).map(t => text(t)) });

function capabilities(s) {
  const iface = (name, props, extra = {}) => ({
    type: 'AlexaInterface', interface: name, version: '3',
    ...(props ? { properties: { supported: props.map(p => ({ name: p })), proactivelyReported: proactive(), retrievable: true } } : {}),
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
      inputs: M.sourcesOf(s).map(x => ({ name: x.alexa, friendlyNames: x.names.filter(n => n.toUpperCase() !== x.alexa && !reserved(n)) })),
    }),
    iface('Alexa.PlaybackController', null, { supportedOperations: ['Play', 'Pause', 'Stop', 'Next', 'Previous'] }),
    iface('Alexa.ChannelController', ['channel']),
    iface('Alexa.ModeController', ['mode'], {
      instance: 'Radio.SoundProfile',
      capabilityResources: names('sound profile', 'profile', 'sound'),
      configuration: {
        ordered: false,
        supportedModes: profiles.map((p, i) => ({ value: `Profile.${i}`, modeResources: names(spoken(p, 'profile')) })),
      },
    }),
    // Bass and treble are reserved words for a range's name, so they go through Alexa's own equalizer.
    iface('Alexa.EqualizerController', ['bands'], {
      configurations: { bands: { supported: [{ name: 'BASS' }, { name: 'TREBLE' }], range: { minimum: -10, maximum: 10 } } },
    }),
    // Lighting scenes and moods belong to the whole radio ("Alexa, set Shantyman radio to night mode"):
    // moods first, a scene only where no mood has its name (M.allScenes). The dial lights keep effects.
    ...(M.allScenes(s).length ? [iface('Alexa.ModeController', ['mode'], {
      instance: 'Radio.Mood', capabilityResources: names('mood', 'scene', 'lighting scene'),
      configuration: { ordered: false, supportedModes: M.allScenes(s).map((n, i) => {
        const said = spoken(n, 'mood');
        return { value: `Mood.${i}`, modeResources: names(...new Set([said, `${said} mode`])) };
      }) },
    })] : []),
    range('Radio.SleepTimer', 'sleep timer', 0, 180, 5, ['sleep']),
    iface('Alexa.ToggleController', ['toggleState'], { instance: 'Radio.Subwoofer', capabilityResources: names('subwoofer', 'sub') }),
    iface('Alexa.EndpointHealth', ['connectivity']),
  ];
}

function lightCapabilities(s, dial) {
  const iface = (name, props, extra = {}) => ({ type: 'AlexaInterface', interface: name, version: '3',
    ...(props ? { properties: { supported: props.map(p => ({ name: p })), proactivelyReported: proactive(), retrievable: true } } : {}), ...extra });
  const caps = [iface('Alexa'), iface('Alexa.PowerController', ['powerState']), iface('Alexa.BrightnessController', ['brightness']),
    iface('Alexa.ColorController', ['color']), iface('Alexa.ColorTemperatureController', ['colorTemperatureInKelvin']), iface('Alexa.EndpointHealth', ['connectivity'])];
  if (dial) {
    caps.push(iface('Alexa.ModeController', ['mode'], {
      instance: 'Lights.Effect', capabilityResources: names('effect', 'light effect', 'pattern'),
      configuration: { ordered: false, supportedModes: M.EFFECTS.map(([k, label]) => ({ value: `Effect.${k}`, modeResources: names(spoken(label, 'effect')) })) },
    }));
  }
  return caps;
}

// Values are pushed to Alexa as they change (push.mjs) once Send Alexa Events is set up.
const proactive = () => process.env.ALEXA_PROACTIVE === '1';

// Every light is reported as controlled by the radio, so the Alexa app shows them under
// it (one device with parts) and they move with it into a group (Alexa's "relationships").
const partOfRadio = { isControlledBy: [{ endpointId: M.DEVICE_ID }] };
// One radio's endpoints on a link with several: ids (and the radio each part points at) get a prefix.
export const prefixed = (e, pre) => ({
  ...e, endpointId: pre + e.endpointId,
  ...(e.relationships ? { relationships: Object.fromEntries(Object.entries(e.relationships)
    .map(([k, list]) => [k, list.map(r => ({ ...r, endpointId: pre + r.endpointId }))])) } : {}),
});

export function discovery(s) {
  const radio = {
    endpointId: M.DEVICE_ID,
    manufacturerName: M.maker(),
    friendlyName: M.radioName(s),
    description: 'Vintage radio-phonograph',
    displayCategories: ['SPEAKER'],
    capabilities: capabilities(s),
  };
  // Scenes stay as they are: the Alexa app lists them under Scenes, not with devices. The radio lists
  // its lights too (isClusterOf, as Amazon's soundbar example does from the parent's side).
  const all = parts(s), lights = all.filter(e => e.displayCategories[0] === 'LIGHT');
  return [{ ...radio, relationships: { isClusterOf: lights.map(e => ({ endpointId: e.endpointId })) } },
    ...all.map(e => (e.displayCategories[0] === 'LIGHT' ? { ...e, relationships: partOfRadio } : e))];
}

function parts(s) {
  return [{
    endpointId: M.LIGHTS_ID,
    manufacturerName: M.maker(),
    friendlyName: M.lightsName(s),
    description: 'The lights behind the radio\'s dial',
    displayCategories: ['LIGHT'],
    capabilities: lightCapabilities(s, true),
  }, {
    endpointId: M.DRAWER_ID,
    manufacturerName: M.maker(),
    friendlyName: M.drawerName(s),
    description: 'The light in the radio\'s phono drawer (shines when the drawer is open)',
    displayCategories: ['LIGHT'],
    capabilities: lightCapabilities(s, false),
  }, ...M.fittedZones(s).map(z => ({
    endpointId: M.zoneId(z),
    manufacturerName: M.maker(),
    friendlyName: M.zoneName(s, z),
    description: z === 'back' ? 'The glow on the wall behind the radio' : z === 'floor' ? 'The glow on the floor under the radio' : 'A light the radio drives',
    displayCategories: ['LIGHT'],
    capabilities: lightCapabilities(s, false),
  })), ...M.allScenes(s).map((n, i) => ({
    endpointId: M.sceneId(s, i),
    manufacturerName: M.maker(),
    friendlyName: M.sceneName(s, i),
    description: M.isMood(s, n) ? `Radio mood: ${n}` : `Radio lighting scene: ${n}`,
    displayCategories: ['SCENE_TRIGGER'],
    capabilities: [{ type: 'AlexaInterface', interface: 'Alexa', version: '3' },
      { type: 'AlexaInterface', interface: 'Alexa.SceneController', version: '3', supportsDeactivation: false }],
  }))];
}

// The lighting scene now on, as the radio's mood (moods aren't reported as on, so only scenes).
function currentMood(s) {
  const i = s.scene >= 0 ? M.sceneEntries(s).findIndex(e => !e.mood && e.index === s.scene) : -1;
  return i >= 0 ? [{ namespace: 'Alexa.ModeController', name: 'mode', value: `Mood.${i}`, instance: 'Radio.Mood',
    timeOfSample: new Date().toISOString(), uncertaintyInMilliseconds: 500 }] : [];
}

export function properties(s, online, endpointId = M.DEVICE_ID) {
  const t = new Date().toISOString(), p = (namespace, name, value, instance) => ({
    namespace, name, value, timeOfSample: t, uncertaintyInMilliseconds: 500, ...(instance ? { instance } : {}),
  });
  const health = p('Alexa.EndpointHealth', 'connectivity', { value: online ? 'OK' : 'UNREACHABLE' });
  if (endpointId === M.LIGHTS_ID) return [
    health,
    p('Alexa.PowerController', 'powerState', M.lightsOn(s) ? 'ON' : 'OFF'),
    p('Alexa.BrightnessController', 'brightness', s.lights ?? 70),
    p('Alexa.ColorController', 'color', M.hexToHsb(s.dialHex)),
    p('Alexa.ModeController', 'mode', `Effect.${s.fx || 'steady'}`, 'Lights.Effect'),
  ];
  const plain = M.plainLight(endpointId);
  if (plain) return [
    health,
    p('Alexa.PowerController', 'powerState', plain.on(s) ? 'ON' : 'OFF'),
    p('Alexa.BrightnessController', 'brightness', plain.on(s) ? plain.pct(s) : 0),
    p('Alexa.ColorController', 'color', M.hexToHsb(plain.hex(s))),
  ];
  if (M.isScene(endpointId)) return [health];
  const src = M.SOURCES.find(x => x.code === s.src);
  return [
    p('Alexa.EndpointHealth', 'connectivity', { value: online ? 'OK' : 'UNREACHABLE' }),
    p('Alexa.PowerController', 'powerState', s.power ? 'ON' : 'OFF'),
    p('Alexa.Speaker', 'volume', s.volume ?? 0),
    p('Alexa.Speaker', 'muted', !!s.muted),
    ...(src ? [p('Alexa.InputController', 'input', src.alexa)] : []),
    p('Alexa.ChannelController', 'channel', { number: M.freqLabel(s.src, s.khz) || '0', callSign: s.station || '', affiliateCallSign: '' }),
    p('Alexa.ModeController', 'mode', `Profile.${s.profile ?? 0}`, 'Radio.SoundProfile'),
    ...currentMood(s),
    p('Alexa.EqualizerController', 'bands', [{ name: 'BASS', value: s.bass ?? 0 }, { name: 'TREBLE', value: s.treble ?? 0 }]),
    p('Alexa.RangeController', 'rangeValue', s.sleepMin ?? 0, 'Radio.SleepTimer'),
    p('Alexa.ToggleController', 'toggleState', s.subOn === false ? 'OFF' : 'ON', 'Radio.Subwoofer'),
  ];
}

// directive → radio commands (null = not understood; [] = nothing to do)
export function commandsFor(d, s) {
  const { namespace: ns, name } = d.header, p = d.payload || {}, inst = d.header.instance;
  const id = d.endpoint?.endpointId;
  if (M.isScene(id)) return ns === 'Alexa.SceneController' && name === 'Activate' ? M.sceneCmds(s, M.sceneIndexOf(s, id)) : null;
  const plain = M.plainLight(id);
  if (id === M.LIGHTS_ID || plain) {
    const dial = id === M.LIGHTS_ID, zone = dial ? 'dial' : plain.zone;
    const cur = dial ? s.lights ?? 70 : plain.on(s) ? plain.pct(s) : 0;
    const bright = v => (dial ? M.lightsCmds(v) : plain.bright(v));
    if (ns === 'Alexa.PowerController') return dial ? M.lightsPowerCmds(s, name === 'TurnOn') : plain.power(name === 'TurnOn');
    if (ns === 'Alexa.BrightnessController') {
      if (name === 'SetBrightness') return bright(p.brightness);
      if (name === 'AdjustBrightness') return bright(cur + p.brightnessDelta);
    }
    if (ns === 'Alexa.ColorController' && name === 'SetColor') return M.colorCmds(zone, { hex: M.hsbToHex(p.color.hue, p.color.saturation, 1) });
    if (ns === 'Alexa.ColorTemperatureController') {
      const k = name === 'SetColorTemperature' ? p.colorTemperatureInKelvin
        : name === 'IncreaseColorTemperature' ? 6500 : name === 'DecreaseColorTemperature' ? 2200 : 0;
      return k ? M.colorCmds(zone, { kelvin: k }) : null;
    }
    if (dial && ns === 'Alexa.ModeController' && name === 'SetMode') {
      const [kind, v] = String(p.mode).split('.');
      if (inst === 'Lights.Effect' && kind === 'Effect') return M.effectCmds(v);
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
      if (inst === 'Radio.Mood' && name === 'SetMode') return M.sceneCmds(s, parseInt(String(p.mode).split('.')[1], 10));
      return null;
    case 'Alexa.ToggleController':
      if (inst === 'Radio.Subwoofer') return M.subCmds(name === 'TurnOn');
      return null;
    case 'Alexa.EqualizerController': {
      // "turn up the bass" comes without a levelDelta: one step of 2, like the app's tone buttons.
      const out = [];
      for (const b of p.bands || []) {
        const kind = { BASS: 'bass', TREBLE: 'treble' }[b.name];
        if (!kind) continue;
        const cur = s[kind] ?? 0;
        const v = name === 'SetBands' ? b.value : name === 'ResetBands' ? 0
          : name === 'AdjustBands' ? cur + (b.levelDirection === 'DOWN' ? -1 : 1) * (b.levelDelta ?? 2) : undefined;
        if (typeof v === 'number' && Number.isFinite(v)) out.push(...M.toneCmds(kind, v));
      }
      return out.length ? out : null;
    }
    case 'Alexa.RangeController': {
      if (inst !== 'Radio.SleepTimer') return null;
      const cur = s.sleepMin ?? 0;
      const v = name === 'SetRangeValue' ? p.rangeValue
        : name === 'AdjustRangeValue' ? cur + (p.rangeValueDeltaDefault ? Math.sign(p.rangeValueDelta) * 15 : p.rangeValueDelta) : undefined;
      return v === undefined ? null : M.sleepCmds(v);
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
  if (!(await deps.verify(token))) return error(d, 'INVALID_AUTHORIZATION_CREDENTIAL', 'Link the skill again.');
  const { state: s, online } = await deps.getState();
  if (ns === 'Alexa.Discovery' && name === 'Discover')
    return { event: { header: header(d, 'Alexa.Discovery', 'Discover.Response'), payload: { endpoints: discovery(s) } } };
  if (ns === 'Alexa' && name === 'ReportState')
    return { event: { header: header(d, 'Alexa', 'StateReport'), endpoint: endpointOf(d), payload: {} }, context: { properties: properties(s, online, d.endpoint?.endpointId) } };
  if (!online) return error(d, 'ENDPOINT_UNREACHABLE', 'The radio is offline.');
  const cmds = commandsFor({ ...d, header: { ...d.header } }, s);
  if (ns === 'Alexa.SceneController' && cmds) {  // scenes answer with "activation started"
    await deps.send(cmds);
    return { event: { header: header(d, 'Alexa.SceneController', 'ActivationStarted'), endpoint: endpointOf(d),
      payload: { cause: { type: 'VOICE_INTERACTION' }, timestamp: new Date().toISOString() } }, context: {} };
  }
  if (cmds === null) {
    if (ns === 'Alexa.ChannelController') return error(d, 'INVALID_VALUE', 'No station like that on the radio.');
    if (M.isScene(d.endpoint?.endpointId)) return error(d, 'NO_SUCH_ENDPOINT', 'That lighting scene isn\'t on the radio any more. Say "Alexa, discover devices".');
    if (ns === 'Alexa.PlaybackController' && s.src === 'PHONO') return error(d, 'NOT_SUPPORTED_IN_CURRENT_MODE', 'A record has no next track.');
    return error(d, 'INVALID_DIRECTIVE', `Not supported: ${ns}.${name}`);
  }
  if (cmds.length) await deps.send(cmds);
  return { event: { header: header(d, 'Alexa', 'Response'), endpoint: endpointOf(d), payload: {} }, context: { properties: properties(M.predict(s, cmds), true, d.endpoint?.endpointId) } };
}
