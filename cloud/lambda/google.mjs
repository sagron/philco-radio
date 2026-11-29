// Google Home cloud-to-cloud fulfillment: SYNC, QUERY, EXECUTE, DISCONNECT. Two devices: the
// dial lights (a light: on/off and brightness), and the radio, as a speaker with power, volume/mute, inputs (sources), transport (next/previous/
// pause/resume/stop), channels (stations), modes (sound profile), toggles (subwoofer) and a
// timer (sleep timer).
import * as M from './model.mjs';

const T = t => `action.devices.traits.${t}`;
const syn = (...list) => [{ lang: 'en', name_synonym: list }];

export function syncDevice(s, swVersion = '') {
  const name = M.displayName(s);
  const profiles = s.profiles?.length ? s.profiles : ['Vintage', 'Music', 'Voice', 'Late night'];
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
    name: { name, defaultNames: ['Philco radio'], nicknames: [name, 'radio'] },
    willReportState: false,
    deviceInfo: { manufacturer: 'Philco (refit)', model: '46-1209', swVersion: String(swVersion || '') },
    attributes: {
      volumeMaxLevel: 100, volumeCanMuteAndUnmute: true, levelStepSize: 5, commandOnlyVolume: false,
      availableInputs: M.SOURCES.map(x => ({ key: x.code, names: syn(x.label, ...x.names.filter(n => n !== x.label)) })),
      orderedInputs: true,
      transportControlSupportedCommands: ['NEXT', 'PREVIOUS', 'PAUSE', 'RESUME', 'STOP'],
      availableChannels: channels.slice(0, 100),
      commandOnlyChannels: false,
      availableModes: [{
        name: 'profile', name_values: syn('sound profile', 'profile', 'sound'), ordered: false,
        settings: profiles.map((p, i) => ({ setting_name: `p${i}`, setting_values: [{ lang: 'en', setting_synonym: [p] }] })),
      }],
      availableToggles: [{ name: 'subwoofer', name_values: syn('subwoofer', 'sub', 'bass speaker') }],
      maxTimerLimitSec: 180 * 60, commandOnlyTimer: false,
    },
  };
}

export function lightsDevice(s) {
  return {
    id: M.LIGHTS_ID,
    type: 'action.devices.types.LIGHT',
    traits: [T('OnOff'), T('Brightness')],
    name: { name: M.lightsName(s), defaultNames: ['Philco dial lights'], nicknames: [M.lightsName(s), 'dial lights'] },
    willReportState: false,
    deviceInfo: { manufacturer: 'Philco (refit)', model: '46-1209 dial' },
    attributes: { commandOnlyBrightness: false },
  };
}

export const lightsStates = (s, online) => ({ online: !!online, on: M.lightsOn(s), brightness: s.lights ?? 70 });

export function lightsCommandsFor(c, s) {
  const p = c.params || {}, n = c.command.replace('action.devices.commands.', '');
  if (n === 'OnOff') return M.lightsPowerCmds(s, p.on);
  if (n === 'BrightnessAbsolute') return M.lightsCmds(p.brightness);
  if (n === 'BrightnessRelative') return M.lightsCmds((s.lights ?? 70) + (p.brightnessRelativePercent ?? (p.brightnessRelativeWeight ?? 1) * 10));
  return null;
}

export function states(s, online) {
  return {
    online: !!online,
    on: !!s.power,
    currentVolume: s.volume ?? 0,
    isMuted: !!s.muted,
    currentInput: s.src || 'FM',
    currentModeSettings: { profile: `p${s.profile ?? 0}` },
    currentToggleSettings: { subwoofer: s.subOn !== false },
    timerRemainingSec: s.sleepMin ? s.sleepMin * 60 : -1,
    timerPaused: false,
    playbackState: M.isPlaying(s) ? 'PLAYING' : 'PAUSED',
  };
}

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
      const i = M.SOURCES.findIndex(x => x.code === s.src), k = M.SOURCES.length;
      return M.sourceCmds(s, M.SOURCES[(i + (n === 'NextInput' ? 1 : -1) + k) % k].code);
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
      const v = p.updateModeSettings?.profile;
      return v ? M.profileCmds(s, parseInt(v.slice(1), 10)) : null;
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

// deps: {verify(token), getState() → {state, online}, send(cmds), version}
export async function handle(body, bearer, deps) {
  if (!deps.verify(bearer)) return { status: 401, body: { error: 'invalid_token' } };
  const requestId = body.requestId, input = (body.inputs || [])[0] || {};
  const { state: s, online } = await deps.getState();
  switch (input.intent) {
    case 'action.devices.SYNC':
      return { status: 200, body: { requestId, payload: { agentUserId: 'philco-owner', devices: [syncDevice(s, deps.version), lightsDevice(s)] } } };
    case 'action.devices.QUERY':
      return { status: 200, body: { requestId, payload: { devices: { [M.DEVICE_ID]: states(s, online), [M.LIGHTS_ID]: lightsStates(s, online) } } } };
    case 'action.devices.DISCONNECT':
      return { status: 200, body: {} };
    case 'action.devices.EXECUTE': {
      const out = [];
      let cur = s;
      for (const group of input.payload?.commands || []) {
        const ids = (group.devices || []).map(x => x.id).filter(id => id === M.DEVICE_ID || id === M.LIGHTS_ID);
        for (const id of ids.length ? ids : [M.DEVICE_ID]) {
          const light = id === M.LIGHTS_ID;
          for (const ex of group.execution || []) {
            if (!online) { out.push({ ids: [id], status: 'OFFLINE', errorCode: 'deviceOffline' }); continue; }
            const cmds = light ? lightsCommandsFor(ex, cur) : commandsFor(ex, cur);
            if (cmds === null) {
              const code = ex.command.endsWith('selectChannel') ? 'noAvailableChannel' : cur.src === 'PHONO' && /media/.test(ex.command) ? 'functionNotSupported' : 'notSupported';
              out.push({ ids: [id], status: 'ERROR', errorCode: code });
              continue;
            }
            if (cmds.length) await deps.send(cmds);
            cur = M.predict(cur, cmds);
            out.push({ ids: [id], status: 'SUCCESS', states: light ? lightsStates(cur, true) : states(cur, true) });
          }
        }
      }
      return { status: 200, body: { requestId, payload: { commands: out } } };
    }
  }
  return { status: 400, body: { requestId, payload: { errorCode: 'protocolError' } } };
}
