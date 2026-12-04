// Google Home cloud-to-cloud fulfillment: SYNC, QUERY, EXECUTE, DISCONNECT. Devices: the dial
// lights, drawer light, back-wall and floor glows (on/off, brightness, color; the dial also effect), one scene
// per lighting scene ("Hey Google, activate Shantyman Night"), and the radio, as a speaker with power, volume/mute, inputs (sources), transport (next/previous/
// pause/resume/stop), channels (stations), modes (sound profile), toggles (subwoofer) and a
// timer (sleep timer).
import * as M from './model.mjs';

const T = t => `action.devices.traits.${t}`;
const syn = (...list) => [{ lang: 'en', name_synonym: list }];

// States are pushed to Google as they change (push.mjs) once HomeGraph is set up.
const reports = () => process.env.GOOGLE_REPORT_STATE === '1';
// Every device of one radio, as SYNC lists them.
// The owner's room (Setup → Alexa & Google) goes on every device as a hint: Google Home puts them
// there when they first appear (one room per device; it ignores the hint for people with two homes).
const roomOf = s => String(s?.room || '').replace(/[^\p{L}\p{N}' -]/gu, ' ').replace(/\s+/g, ' ').trim().slice(0, 30);
export const syncDevices = (s, version = '') => {
  const room = roomOf(s);
  return [syncDevice(s, version), lightsDevice(s), drawerDevice(s), ...zoneDevices(s), ...sceneDevices(s)].map(d => (room ? { ...d, roomHint: room } : d));
};

export function syncDevice(s, swVersion = '') {
  // Just the radio's own name: Gemini hears "radio" in a device's name as a request for radio
  // stations ("turn on the radio" plays one), so Google gets no "… radio" name or nickname.
  // Alexa keeps "<name> radio" (M.radioName).
  // "<name> console" too: a device word steers Gemini to the device, where the bare name can read
  // as music ("Shantyman" as sea shanties).
  const name = M.displayName(s);
  const profiles = s.profiles?.length ? s.profiles : ['Vintage', 'Music', 'Voice', 'Late night'];
  const moods = M.allScenes(s);
  const channels = [];
  (s.stations || []).forEach((st, i) => {
    const num = M.freqLabel(st.b, st.k);
    if (!st.n && !num) return;
    channels.push({ key: `s${i}`, names: [st.n || `${num} ${st.b}`].filter(Boolean), number: num });
  });
  (s.inet || []).forEach((n, i) => n && channels.push({ key: `i${i}`, names: [n] }));
  return {
    id: M.DEVICE_ID,
    type: 'action.devices.types.SPEAKER',
    traits: [T('OnOff'), T('Volume'), T('InputSelector'), T('TransportControl'), T('Channel'), T('Modes'), T('Toggles'), T('Timer')],
    name: { name, defaultNames: ['Shantyman radio'], nicknames: [...M.heard(name), ...M.heard(`${name} console`)] },
    willReportState: reports(),
    deviceInfo: { manufacturer: M.maker(), model: '46-1209', swVersion: String(swVersion || '') },
    attributes: {
      volumeMaxLevel: 100, volumeCanMuteAndUnmute: true, levelStepSize: 5, commandOnlyVolume: false,
      availableInputs: M.sourcesOf(s).map(x => ({ key: x.code, names: syn(x.label, ...x.names.filter(n => n !== x.label)) })),
      orderedInputs: true,
      transportControlSupportedCommands: ['NEXT', 'PREVIOUS', 'PAUSE', 'RESUME', 'STOP'],
      availableChannels: channels.slice(0, 100),
      commandOnlyChannels: false,
      availableModes: [{
        name: 'profile', name_values: syn('sound profile', 'profile', 'sound'), ordered: false,
        settings: profiles.map((p, i) => ({ setting_name: `p${i}`, setting_values: [{ lang: 'en', setting_synonym: [p] }] })),
      }, ...(moods.length ? [{
        // Lighting scenes and moods belong to the whole radio ("set Shantyman to night mode"), not to
        // the dial lights, where Google used to send them.
        name: 'mood', name_values: syn('mood', 'scene', 'lighting scene', 'lighting'), ordered: false,
        settings: moods.map((n, i) => ({ setting_name: `m${i}`, setting_values: [{ lang: 'en', setting_synonym: [...new Set([n, `${n} mode`, `${n} scene`])] }] })),
      }] : [])],
      availableToggles: [{ name: 'subwoofer', name_values: syn('subwoofer', 'sub', 'bass speaker') }],
      maxTimerLimitSec: 180 * 60, commandOnlyTimer: false,
    },
  };
}

// The lights: dial (on/off, brightness, color, effect, scene), drawer and back wall (on/off,
// brightness, color).
const LIGHT_INFO = {
  [M.LIGHTS_ID]: { name: M.lightsName, def: 'Shantyman dial lights', nick: 'dial lights', model: '46-1209 dial' },
  [M.DRAWER_ID]: { name: M.drawerName, def: 'Shantyman drawer light', nick: 'drawer light', model: '46-1209 drawer' },
};
const zoneInfo = z => ({ name: s => M.zoneName(s, z), def: `Shantyman ${z === 'back' ? 'back light' : z === 'floor' ? 'floor light' : 'light ' + M.ZONES.indexOf(z)}`,
  nick: null, model: z === 'back' ? '46-1209 back wall' : z === 'floor' ? '46-1209 floor' : 'Light zone' });
function lightDevice(s, id) {
  const dial = id === M.LIGHTS_ID, z = M.zoneOf(id), info = LIGHT_INFO[id] || zoneInfo(z), name = info.name(s);
  return {
    id,
    type: 'action.devices.types.LIGHT',
    traits: [T('OnOff'), T('Brightness'), T('ColorSetting'), ...(dial ? [T('Modes')] : [])],
    name: { name, defaultNames: [info.def], nicknames: [...new Set([...M.heard(name), info.nick || M.zoneNick(s, z)])] },
    willReportState: reports(),
    deviceInfo: { manufacturer: M.maker(), model: info.model },
    attributes: {
      commandOnlyBrightness: false,
      colorModel: 'rgb', colorTemperatureRange: { temperatureMinK: 1800, temperatureMaxK: 9000 },
      ...(dial ? { availableModes: [
        { name: 'effect', name_values: syn('effect', 'light effect', 'pattern'), ordered: false,
          settings: M.EFFECTS.map(([k, label]) => ({ setting_name: k, setting_values: [{ lang: 'en', setting_synonym: [label] }] })) },
      ] } : {}),
    },
  };
}
export const lightsDevice = s => lightDevice(s, M.LIGHTS_ID);
export const drawerDevice = s => lightDevice(s, M.DRAWER_ID);
export const zoneDevices = s => M.fittedZones(s).map(z => lightDevice(s, M.zoneId(z)));
export const backDevices = zoneDevices;
export const sceneDevices = s => M.allScenes(s).map((n, i) => ({
  id: M.sceneId(s, i), type: 'action.devices.types.SCENE', traits: [T('Scene')],
  name: { name: M.sceneName(s, i), defaultNames: [`Shantyman ${n}`], nicknames: M.heard(M.sceneName(s, i)) }, willReportState: reports(),
  attributes: { sceneReversible: false },
}));

export const lightsStates = (s, online) => ({
  online: !!online, on: M.lightsOn(s), brightness: s.lights ?? 70, color: { spectrumRgb: M.hexToInt(s.dialHex) },
  currentModeSettings: { effect: s.fx || 'steady' },
});
export const plainStates = (id, s, online) => {
  const L = M.plainLight(id);
  return { online: !!online, on: L.on(s), brightness: L.on(s) ? L.pct(s) : 0, color: { spectrumRgb: M.hexToInt(L.hex(s)) } };
};
export const drawerStates = (s, online) => plainStates(M.DRAWER_ID, s, online);

// id: the dial lights (default), or one of the plain lights (drawer, back wall).
export function lightsCommandsFor(c, s, id = M.LIGHTS_ID) {
  const dial = id === M.LIGHTS_ID, L = M.plainLight(id);
  const p = c.params || {}, n = c.command.replace('action.devices.commands.', ''), zone = dial ? 'dial' : L.zone;
  const cur = dial ? s.lights ?? 70 : L.on(s) ? L.pct(s) : 0;
  const bright = v => (dial ? M.lightsCmds(v) : L.bright(v));
  if (n === 'OnOff') return dial ? M.lightsPowerCmds(s, p.on) : L.power(p.on);
  if (n === 'BrightnessAbsolute') return bright(p.brightness);
  if (n === 'BrightnessRelative') return bright(cur + (p.brightnessRelativePercent ?? (p.brightnessRelativeWeight ?? 1) * 10));
  if (n === 'ColorAbsolute') {
    const col = p.color || {};
    if (col.spectrumRGB !== undefined) return M.colorCmds(zone, { hex: M.intToHex(col.spectrumRGB) });
    if (col.temperature || col.temperatureK) return M.colorCmds(zone, { kelvin: col.temperature || col.temperatureK });
    return null;
  }
  if (dial && n === 'SetModes') {
    const m = p.updateModeSettings || {};
    if (m.effect) return M.effectCmds(m.effect);
  }
  return null;
}

export function states(s, online) {
  return {
    online: !!online,
    on: !!s.power,
    currentVolume: s.volume ?? 0,
    isMuted: !!s.muted,
    currentInput: s.src || 'FM',
    currentModeSettings: { profile: `p${s.profile ?? 0}`, ...currentMood(s) },
    currentToggleSettings: { subwoofer: s.subOn !== false },
    timerRemainingSec: s.sleepMin ? s.sleepMin * 60 : -1,
    timerPaused: false,
    playbackState: M.isPlaying(s) ? 'PLAYING' : 'PAUSED',
  };
}

// The lighting scene now on, as the radio's mood setting (moods aren't reported as on, so only scenes).
const currentMood = s => {
  const i = s.scene >= 0 ? M.sceneEntries(s).findIndex(e => !e.mood && e.index === s.scene) : -1;
  return i >= 0 ? { mood: `m${i}` } : {};
};

// One EXECUTE command → radio commands (null = not supported; [] = nothing to do).
export function commandsFor(c, s) {
  const p = c.params || {}, n = c.command.replace('action.devices.commands.', '');
  switch (n) {
    case 'OnOff': return M.powerCmds(p.on);
    case 'setVolume': return M.volumeCmds(s, { set: p.volumeLevel });
    case 'volumeRelative': return M.volumeCmds(s, { delta: (p.relativeSteps ?? 1) * 5 });
    case 'mute': return M.volumeCmds(s, { mute: p.mute });
    case 'SetInput': return M.sourceCmds(s, p.newInput);
    case 'NextInput': case 'PreviousInput': {
      const list = M.presentOf(s), i = list.findIndex(x => x.code === s.src), k = list.length;
      return M.sourceCmds(s, list[(i + (n === 'NextInput' ? 1 : -1) + k) % k].code);
    }
    case 'mediaNext': return M.transportCmds(s, 'next');
    case 'mediaPrevious': return M.transportCmds(s, 'previous');
    case 'mediaPause': return M.transportCmds(s, 'pause');
    case 'mediaResume': return M.transportCmds(s, 'resume');
    case 'mediaStop': return M.transportCmds(s, 'stop');
    case 'selectChannel': {
      const key = p.channelCode || '';
      if (/^s\d+$/.test(key)) { const st = (s.stations || [])[+key.slice(1)]; if (st) return M.tuneCmds(s, st.b, st.k); }
      if (/^i\d+$/.test(key)) return [...(s.power ? [] : [{ cmd: 'power', on: true }]), { cmd: 'source', name: 'INTERNET' }, { cmd: 'playInternet', i: +key.slice(1) }];
      return M.channelCmds(s, { number: p.channelNumber, name: p.channelName });
    }
    case 'relativeChannel': return M.stepCmds(s, Math.sign(p.relativeChannelChange || 1));
    case 'SetModes': {
      const m = p.updateModeSettings || {}, out = [];
      if (m.profile) out.push(...(M.profileCmds(s, parseInt(m.profile.slice(1), 10)) || []));
      if (m.mood) out.push(...(M.sceneCmds(s, parseInt(m.mood.slice(1), 10)) || []));
      return out.length ? out : null;
    }
    case 'SetToggles': {
      const v = p.updateToggleSettings?.subwoofer;
      return v === undefined ? null : M.subCmds(v);
    }
    case 'TimerStart': return M.sleepCmds(Math.ceil((p.timerTimeSec || 0) / 60));
    case 'TimerAdjust': return M.sleepCmds((s.sleepMin || 0) + Math.round((p.timerTimeSec || 0) / 60));
    case 'TimerCancel': return M.sleepCmds(0);
  }
  return null;
}

const known = id => [M.DEVICE_ID, M.LIGHTS_ID, M.DRAWER_ID].includes(id) || !!M.zoneOf(id) || M.isScene(id);
export function stateFor(id, s, online) {
  if (id === M.LIGHTS_ID) return lightsStates(s, online);
  if (M.plainLight(id)) return plainStates(id, s, online);
  if (M.isScene(id)) return { online: !!online && M.sceneIndexOf(s, id) >= 0 };
  return states(s, online);
}
function commandsForDevice(id, ex, s) {
  if (id === M.LIGHTS_ID || M.plainLight(id)) return lightsCommandsFor(ex, s, id);
  if (M.isScene(id)) return ex.command.endsWith('ActivateScene') && !ex.params?.deactivate ? M.sceneCmds(s, M.sceneIndexOf(s, id)) : null;
  return commandsFor(ex, s);
}

// deps: {verify(token), getState() → {state, online}, send(cmds), version}
export async function handle(body, bearer, deps) {
  if (!(await deps.verify(bearer))) return { status: 401, body: { error: 'invalid_token' } };
  const requestId = body.requestId, input = (body.inputs || [])[0] || {};
  const { state: s, online } = await deps.getState();
  switch (input.intent) {
    case 'action.devices.SYNC':
      return { status: 200, body: { requestId, payload: { agentUserId: 'shantyman-owner', devices: syncDevices(s, deps.version) } } };
    case 'action.devices.QUERY':
      return { status: 200, body: { requestId, payload: { devices: Object.fromEntries((input.payload?.devices || [{ id: M.DEVICE_ID }]).map(x => [x.id, stateFor(x.id, s, online)])) } } };
    case 'action.devices.DISCONNECT':
      return { status: 200, body: {} };
    case 'action.devices.EXECUTE': {
      const out = [];
      let cur = s;
      for (const group of input.payload?.commands || []) {
        const ids = (group.devices || []).map(x => x.id).filter(known);
        for (const id of ids.length ? ids : [M.DEVICE_ID]) {
          for (const ex of group.execution || []) {
            if (!online) { out.push({ ids: [id], status: 'OFFLINE', errorCode: 'deviceOffline' }); continue; }
            const cmds = commandsForDevice(id, ex, cur);
            if (cmds === null) {
              const code = M.isScene(id) ? 'deviceNotFound' : ex.command.endsWith('selectChannel') ? 'noAvailableChannel' : cur.src === 'PHONO' && /media/.test(ex.command) ? 'functionNotSupported' : 'notSupported';
              out.push({ ids: [id], status: 'ERROR', errorCode: code });
              continue;
            }
            if (cmds.length) await deps.send(cmds);
            cur = M.predict(cur, cmds);
            out.push({ ids: [id], status: 'SUCCESS', states: stateFor(id, cur, true) });
          }
        }
      }
      return { status: 200, body: { requestId, payload: { commands: out } } };
    }
  }
  return { status: 400, body: { requestId, payload: { errorCode: 'protocolError' } } };
}
