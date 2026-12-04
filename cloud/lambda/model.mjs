// What the radio can do by voice, and how Alexa / Google requests turn into radio commands.
// Pure functions (no AWS), so they're tested in CI (cd cloud/lambda && npm test).
//
// `s` is the radio's reported state from its AWS IoT shadow (src/cloud.cpp):
//   {name, power, volume, muted, src, khz, station, playing, profile, profiles[],
//    treble, bass, subOn, sleepMin, lights, dialHex, fx, drawerOn/Pct/Hex, <zone>N/On/Pct/Hex/Name for back, floor, z2..z7,
//    scenes[], scene, stations:[{n,b,k,f}], inet:[names]}

export const DEVICE_ID = 'shantyman-radio';
export const LIGHTS_ID = 'shantyman-dial-lights';  // the dial lights, as their own light device
export const DRAWER_ID = 'shantyman-drawer-light';  // the phono drawer light, also a light device
export const BACK_ID = 'shantyman-back-light';      // the back-wall glow, offered once it's fitted (backN > 0)
export const FLOOR_ID = 'shantyman-floor-light';    // the floor glow under the base, once fitted (floorN > 0)
export const hasBack = s => (s?.backN || 0) > 0;
export const hasFloor = s => (s?.floorN || 0) > 0;
// Light zones, as the radio names them (src/ambient.h). back and floor keep their first device
// ids so existing Alexa / Google links don't lose them; z2..z7 get shantyman-zone-<id>. A zone is
// offered once it's fitted (<id>N > 0) and goes by the name its owner gave it (<id>Name).
export const ZONES = ['back', 'floor', 'z2', 'z3', 'z4', 'z5', 'z6', 'z7'];
export const ZONE_PREFIX = 'shantyman-zone-';
export const zoneId = z => (z === 'back' ? BACK_ID : z === 'floor' ? FLOOR_ID : ZONE_PREFIX + z);
export const zoneOf = id => ZONES.find(z => zoneId(z) === id);
export const fittedZones = s => ZONES.filter(z => (s?.[z + 'N'] || 0) > 0);
export const SCENE_PREFIX = 'shantyman-scene-';       // one scene device per lighting scene
// Scene devices are known by the scene's name (not its place in the list), so removing or
// reordering scenes on the radio can never make "Shantyman Night" switch on a different scene.
// Scene devices: the radio's moods (Party, Dinner…: lights, music, volume at once), then the
// lighting scenes whose names no mood uses.
// Each entry keeps the radio's id (s.moodIds / s.sceneIds, when the radio sends them), so a device
// stays the same device when it's renamed, and commands name the id.
export function sceneEntries(s) {
  const moods = (s.moods || []).map((name, i) => ({ name, mood: true, id: s.moodIds?.[i] }));
  const taken = new Set(moods.map(m => norm(m.name)));
  const scenes = (s.scenes || []).map((name, index) => ({ name, mood: false, index, id: s.sceneIds?.[index] })).filter(x => !taken.has(norm(x.name)));
  return [...moods, ...scenes].map(e => ({ ...e, key: e.id ? (e.mood ? 'm.' : 's.') + e.id : e.name }));
}
export const allScenes = s => sceneEntries(s).map(e => e.name);
export const isMood = (s, n) => (s.moods || []).some(x => norm(x) === norm(n));
export const sceneId = (s, i) => SCENE_PREFIX + Buffer.from(String(sceneEntries(s)[i]?.key ?? i)).toString('base64url');
export const isScene = id => String(id).startsWith(SCENE_PREFIX);
export function sceneIndexOf(s, id) {
  if (!isScene(id)) return -1;
  const name = Buffer.from(String(id).slice(SCENE_PREFIX.length), 'base64url').toString();
  return sceneEntries(s).findIndex(e => e.key === name || e.name.toLowerCase() === name.toLowerCase());
}

// Light effects (lib/core/light_fx.cpp) with the names people say.
export const EFFECTS = [
  ['steady', 'Steady'], ['breathe', 'Breathe'], ['flicker', 'Flicker'], ['drift', 'Drift'], ['rainbow', 'Rainbow'],
  ['colorCycle', 'Color cycle'], ['wave', 'Wave'], ['scanner', 'Scanner'], ['chase', 'Chase'], ['twinkle', 'Twinkle'],
  ['musicLevel', 'Music level'], ['musicBeat', 'Music beat'], ['musicVu', 'Music meter'], ['musicSpectrum', 'Music spectrum'],
  ['musicRainbow', 'Music rainbow'],
];

// Sources. Alexa only accepts names from its own list for inputs, so each gets one of those
// plus friendly names people actually say ("change the input to Bluetooth on Shantyman").
export const SOURCES = [
  { code: 'FM', label: 'FM', alexa: 'TUNER', names: ['FM', 'FM radio', 'Radio'] },
  { code: 'AM', label: 'AM', alexa: 'LINE 1', names: ['AM', 'AM radio'] },
  { code: 'SW', label: 'Shortwave', alexa: 'LINE 2', names: ['Shortwave', 'Short wave', 'SW'] },
  { code: 'PHONO', label: 'Phono', alexa: 'PHONO', names: ['Phono', 'Record player', 'Turntable', 'Records'], phono: true },
  { code: 'BT', label: 'Bluetooth', alexa: 'AUX 1', names: ['Bluetooth'] },
  { code: 'USB', label: 'USB', alexa: 'AUX 2', names: ['USB', 'USB drive'], comes: 'usb' },
  { code: 'NET', label: 'Music library', alexa: 'MEDIA PLAYER', names: ['Music library', 'Network', 'Plex', 'Library'], comes: 'lib' },
  { code: 'INTERNET', label: 'Internet radio', alexa: 'AUX 3', names: ['Internet radio', 'Internet', 'Streaming'] },
  // An outside input (a TV, console or computer); only for radios that report one is wired (state.tv).
  { code: 'TV', label: 'TV', alexa: 'TV', names: ['TV', 'Television'], tv: true },
];
// The sources this radio has: TV only where it's wired, Phono unless the owner says there's no
// turntable (neither can be detected, so they're set in the app).
export const sourcesOf = s => SOURCES.filter(x => (!x.tv || s?.tv) && (!x.phono || s?.phono !== false));
// …and the ones there right now: a USB drive or media server that wasn't found is skipped when
// stepping through inputs. Asking for one by name still goes to the radio, which looks again.
export const presentOf = s => sourcesOf(s).filter(x => !x.comes || s?.[x.comes] !== false);
export const BANDS = ['AM', 'FM', 'SW'];
const LIVE = new Set(['AM', 'FM', 'SW', 'INTERNET', 'PHONO', 'TV']);  // can't pause: play/pause mutes

const norm = t => String(t ?? '').toLowerCase().replace(/[^a-z0-9.]+/g, ' ').trim();
const clamp = (v, lo, hi) => Math.max(lo, Math.min(hi, Math.round(v)));

export function sourceFromSpoken(text) {
  const t = norm(text);
  if (!t) return null;
  for (const s of SOURCES)
    if ([s.code, s.label, s.alexa, ...s.names].some(n => norm(n) === t)) return s.code;
  return null;
}

export function freqLabel(src, khz) {
  if (src === 'FM') return (khz / 1000).toFixed(1);
  if (src === 'SW') return (khz / 1000).toFixed(2).replace(/0$/, '');
  if (src === 'AM') return String(khz);
  return '';
}

// ---------------------------------------------------------------- building commands
const on = s => (s.power ? [] : [{ cmd: 'power', on: true }]);

export function powerCmds(want) { return [{ cmd: 'power', on: !!want }]; }

export function sourceCmds(s, code) {
  if (!sourcesOf(s).some(x => x.code === code)) return null;
  return [...on(s), { cmd: 'source', name: code }];
}

export function tuneCmds(s, band, khz) {
  const c = [...on(s)];
  if (s.src !== band) c.push({ cmd: 'source', name: band });
  c.push({ cmd: 'tune', khz });
  return c;
}

export function volumeCmds(s, { set, delta, mute }) {
  if (mute !== undefined) return [{ cmd: 'mute', on: !!mute }];
  const v = set !== undefined ? set : (s.volume ?? 25) + delta;
  const c = [{ cmd: 'volume', value: clamp(v, 0, 100) }];
  if (s.muted && (set !== undefined || delta > 0)) c.push({ cmd: 'mute', on: false });
  return c;
}

export function isPlaying(s) {
  if (!s.power) return false;
  return LIVE.has(s.src) ? !s.muted : !!s.playing;
}

// Next / previous: stations on the radio bands and internet radio, tracks for Bluetooth,
// USB and the music library; nothing on a record.
export function stepCmds(s, dir) {
  if (s.src === 'PHONO') return null;
  if (['BT', 'USB', 'NET'].includes(s.src)) return [{ cmd: 'track', dir }];
  return [...on(s), { cmd: 'next', dir }];
}

export function transportCmds(s, action) {
  switch (action) {
    case 'play': case 'resume':
      return !s.power ? on(s) : isPlaying(s) ? [] : [{ cmd: 'playPause' }];
    case 'pause': case 'stop':
      return isPlaying(s) ? [{ cmd: 'playPause' }] : [];
    case 'next': return stepCmds(s, 1);
    case 'previous': return stepCmds(s, -1);
    default: return null;
  }
}

// "Tune Shantyman to 97.3" / "change the channel to WXRT" / "channel 3" (favorite #3) /
// "put on BBC World Service" (internet radio by name).
export function channelCmds(s, { number, name } = {}) {
  const stations = s.stations || [], inet = s.inet || [];
  if (number !== undefined && number !== null && String(number).trim() !== '') {
    const t = String(number).trim().replace(',', '.');
    const x = parseFloat(t);
    if (!isNaN(x)) {
      if (!t.includes('.') && x >= 1 && x < 100) {             // favorite by position
        // A link made for a profile uses that profile's favorites: the radio holds the list.
        if (s.voiceProfile) return [...on(s), { cmd: 'favoriteN', n: x, profile: s.voiceProfile }];
        const favs = stations.filter(st => st.f);
        const f = favs[x - 1];
        if (f) return tuneCmds(s, f.b, f.k);
      }
      if (x >= 87.5 && x <= 108) return tuneCmds(s, 'FM', Math.round(x * 10) * 100);
      if (x >= 520 && x <= 1710 && Number.isInteger(x)) return tuneCmds(s, 'AM', x);
      if (x >= 2.3 && x <= 30) return tuneCmds(s, 'SW', Math.round(x * 1000));
      if (x >= 2300 && x <= 30000) return tuneCmds(s, 'SW', Math.round(x));
    }
  }
  const q = norm(name);
  if (q) {
    const pick = list => list.find(v => norm(v) === q) ?? list.find(v => norm(v).includes(q) || (q.length > 3 && q.includes(norm(v)) && norm(v).length > 3));
    const st = pick(stations.map(x => x.n || ''));
    if (st) { const x = stations.find(v => (v.n || '') === st); return tuneCmds(s, x.b, x.k); }
    const ni = pick(inet);
    if (ni !== undefined) return [...on(s), { cmd: 'source', name: 'INTERNET' }, { cmd: 'playInternet', i: inet.indexOf(ni) }];
    if (/^\d/.test(q)) return channelCmds(s, { number: q });
  }
  return null;
}

export function profileCmds(s, which) {
  const list = s.profiles || [];
  let i = typeof which === 'number' ? which : list.findIndex(p => norm(p) === norm(which));
  if (i < 0) i = list.findIndex(p => norm(p).includes(norm(which)));
  if (i < 0 || i >= list.length) return null;
  return [{ cmd: 'profile', index: i }];
}

export const toneCmds = (kind, v) => [{ cmd: kind, value: clamp(v, -10, 10) }];          // bass / treble
export const subCmds = want => [{ cmd: 'sub', on: !!want }];
export const sleepCmds = min => [{ cmd: 'sleep', minutes: clamp(min, 0, 180) }];
export const lightsCmds = pct => [{ cmd: 'brightness', value: pct <= 0 ? 0 : clamp(Math.max(4, pct) * 255 / 100, 10, 255) }];
export const lightsOn = s => (s.lights ?? 70) > 0;
// "Turn on the dial lights": back to a normal level if they were off; nothing if already on.
export const lightsPowerCmds = (s, want) => (want ? (lightsOn(s) ? [] : lightsCmds(70)) : lightsCmds(0));

// What the radio will look like after the commands, for the answer sent straight back.
export function predict(s, cmds) {
  const n = structuredClone(s || {});
  for (const c of cmds || []) {
    switch (c.cmd) {
      case 'power': n.power = c.on; break;
      case 'volume': n.volume = c.value; break;
      case 'mute': n.muted = c.on; break;
      case 'source': n.src = c.name; n.power = true; if (!BANDS.includes(c.name)) n.station = ''; break;
      case 'tune': n.khz = c.khz; { const st = (n.stations || []).find(v => v.b === n.src && v.k === c.khz); n.station = st ? st.n : ''; } break;
      case 'playInternet': n.station = (n.inet || [])[c.i] || ''; break;
      case 'playPause': if (LIVE.has(n.src)) n.muted = !n.muted; else n.playing = !n.playing; break;
      case 'profile': n.profile = c.index; break;
      case 'bass': n.bass = c.value; break;
      case 'treble': n.treble = c.value; break;
      case 'sub': n.subOn = c.on; break;
      case 'sleep': n.sleepMin = c.minutes; break;
      case 'brightness': n.lights = Math.round(c.value * 100 / 255); n.scene = -1; break;
      case 'lightColor': if (ZONES.includes(c.zone)) { n[c.zone + 'On'] = true; if (c.hex) n[c.zone + 'Hex'] = c.hex; } else if (c.zone === 'drawer') { n.drawerOn = true; if (c.hex) n.drawerHex = c.hex; } else { if (c.hex) n.dialHex = c.hex; if (!n.lights) n.lights = 71; } n.scene = -1; break;
      case 'lightFx': n.fx = c.fx; n.scene = -1; break;
      case 'drawerLight': n.drawerOn = c.on; n.scene = -1; break;
      case 'drawerBright': n.drawerPct = Math.round(c.value * 100 / 255); n.scene = -1; break;
      case 'backLight': if (c.on !== undefined) n.backOn = c.on; n.scene = -1; break;
      case 'backBright': n.backPct = Math.round(c.value * 100 / 255); n.scene = -1; break;
      case 'floorLight': if (c.on !== undefined) n.floorOn = c.on; n.scene = -1; break;
      case 'floorBright': n.floorPct = Math.round(c.value * 100 / 255); n.scene = -1; break;
      case 'zoneLight': if (ZONES.includes(c.zone) && c.on !== undefined) n[c.zone + 'On'] = c.on; n.scene = -1; break;
      case 'zoneBright': if (ZONES.includes(c.zone)) n[c.zone + 'Pct'] = Math.round(c.value * 100 / 255); n.scene = -1; break;
      case 'lightScene': n.scene = c.id !== undefined ? (n.sceneIds || []).indexOf(c.id) : c.index; break;
    }
  }
  return n;
}

// Who the devices say made them (BRAND to use another name).
export const maker = () => process.env.BRAND || 'Shantyman';
export const displayName = s => (s && s.name) || process.env.DEFAULT_NAME || 'Shantyman';
// The radio itself, by voice: its name alone ("Shantyman", "Philco"). Alexa allows one name per
// device and matches loosely, so "turn on Shantyman" with the radio called "Shantyman radio" went to
// the closest name, "Shantyman drawer light"; with the bare name both phrases reach the radio. Its
// lights and scenes keep "<name> …".
export const radioName = s => displayName(s);
export const lightsName = s => `${displayName(s)} dial lights`;
export const drawerName = s => `${displayName(s)} drawer light`;
// How speech recognition may write a name: "Shantyman" is often heard as "shanty man", which
// matches no device, so Gemini falls back to shanty music. Google gets these as nicknames.
export const heard = n => { const t = String(n || ''); return [...new Set([t, t.replace(/shanty-?man/gi, 'Shanty man')])]; };
export const backName = s => zoneName(s, 'back');
export const floorName = s => zoneName(s, 'floor');
// What a zone is called by voice: "<radio> <owner's name>", with "light" added unless the name
// already says what it is ("Shelf" → "Shantyman shelf light", "Desk lamp" stays). back and floor
// keep "back light" / "floor light" until their owner renames them. Two zones with one name get
// numbers so each stays reachable.
const ZONE_DEFAULTS = { back: ['back light', 'back-wall glow', 'back wall glow'], floor: ['floor light', 'floor glow'] };
const KIND = /\b(light|lights|lamp|lamps|glow|strip|sconce|bulb|leds?|ball)$/i;  // "Disco ball" needs no "light"
function zoneLabel(s, z) {
  const raw = String(s?.[z + 'Name'] || '').replace(/[^\p{L}\p{N}' -]/gu, ' ').replace(/\s+/g, ' ').trim();
  const def = ZONE_DEFAULTS[z];
  if (def && (!raw || def.includes(raw.toLowerCase()))) return def[0];
  if (!raw) return `light ${ZONES.indexOf(z)}`;
  const l = raw.toLowerCase();
  return KIND.test(l) ? l : l + ' light';
}
export function zoneName(s, z) {
  const base = zoneLabel(s, z), taken = ['dial lights', 'drawer light'];
  const same = fittedZones(s).filter(x => zoneLabel(s, x) === base);
  const dup = taken.includes(base) || (same.length > 1 && same.indexOf(z) > 0);
  return `${displayName(s)} ${base}${dup ? ' ' + (same.indexOf(z) + 1 + (taken.includes(base) ? 1 : 0)) : ''}`;
}
export const zoneNick = (s, z) => zoneName(s, z).slice(displayName(s).length + 1);
export const sceneName = (s, i) => `${displayName(s)} ${allScenes(s)[i] || 'scene ' + (i + 1)}`;

// ---------------------------------------------------------------- colors
export function hsbToHex(h, sat, b) {
  const f = n => { const k = (n + h / 60) % 6; return b - b * sat * Math.max(0, Math.min(k, 4 - k, 1)); };
  return '#' + [f(5), f(3), f(1)].map(v => Math.round(v * 255).toString(16).padStart(2, '0')).join('');
}
export function hexToHsb(hex) {
  const v = parseInt(String(hex || '#ffffff').replace('#', ''), 16) || 0;
  const r = (v >> 16 & 255) / 255, g = (v >> 8 & 255) / 255, b = (v & 255) / 255;
  const mx = Math.max(r, g, b), mn = Math.min(r, g, b), d = mx - mn;
  let h = 0;
  if (d) h = mx === r ? ((g - b) / d) % 6 : mx === g ? (b - r) / d + 2 : (r - g) / d + 4;
  return { hue: Math.round((h * 60 + 360) % 360 * 100) / 100, saturation: mx ? Math.round(d / mx * 1000) / 1000 : 0, brightness: Math.round(mx * 1000) / 1000 };
}
export const hexToInt = hex => parseInt(String(hex || '#ffffff').replace('#', ''), 16) || 0;
export const intToHex = n => '#' + (n >>> 0 & 0xffffff).toString(16).padStart(6, '0');

export const colorCmds = (zone, { hex, kelvin }) =>
  [{ cmd: 'lightColor', zone, ...(kelvin ? { kelvin: Math.round(kelvin) } : { hex }) }];
export const drawerPowerCmds = want => [{ cmd: 'drawerLight', on: !!want }];
export const drawerBrightCmds = pct => (pct <= 0 ? drawerPowerCmds(false)
  : [{ cmd: 'drawerLight', on: true }, { cmd: 'drawerBright', value: clamp(Math.max(4, pct) * 255 / 100, 10, 255) }]);
export const backPowerCmds = want => [{ cmd: 'backLight', on: !!want }];
export const backBrightCmds = pct => (pct <= 0 ? backPowerCmds(false)
  : [{ cmd: 'backLight', on: true }, { cmd: 'backBright', value: clamp(Math.max(2, pct) * 255 / 100, 5, 255) }]);
export const floorPowerCmds = want => [{ cmd: 'floorLight', on: !!want }];
export const floorBrightCmds = pct => (pct <= 0 ? floorPowerCmds(false)
  : [{ cmd: 'floorLight', on: true }, { cmd: 'floorBright', value: clamp(Math.max(2, pct) * 255 / 100, 5, 255) }]);
const zonePowerCmds = z => want => [{ cmd: 'zoneLight', zone: z, on: !!want }];
const zoneBrightCmds = z => pct => (pct <= 0 ? zonePowerCmds(z)(false)
  : [{ cmd: 'zoneLight', zone: z, on: true }, { cmd: 'zoneBright', zone: z, value: clamp(Math.max(2, pct) * 255 / 100, 5, 255) }]);
// The plain lights (on/off, brightness, color; no effects or scenes): the drawer, the back wall,
// the floor and the other light zones. back / floor use their own commands so radios from before
// light zones still understand them.
export const plainLight = id => PLAIN_LIGHTS[id] || ((z => z && {
  zone: z, on: s => !!s[z + 'On'], pct: s => s[z + 'Pct'] ?? 50, hex: s => s[z + 'Hex'],
  power: zonePowerCmds(z), bright: zoneBrightCmds(z),
})(zoneOf(id)));
export const PLAIN_LIGHTS = {
  [DRAWER_ID]: { zone: 'drawer', on: s => s.drawerOn !== false, pct: s => s.drawerPct ?? 63, hex: s => s.drawerHex,
    power: drawerPowerCmds, bright: drawerBrightCmds },
  [BACK_ID]: { zone: 'back', on: s => !!s.backOn, pct: s => s.backPct ?? 47, hex: s => s.backHex,
    power: backPowerCmds, bright: backBrightCmds },
  [FLOOR_ID]: { zone: 'floor', on: s => !!s.floorOn, pct: s => s.floorPct ?? 35, hex: s => s.floorHex,
    power: floorPowerCmds, bright: floorBrightCmds },
};
export function effectCmds(name) {
  const q = norm(name).replace(/ /g, '');
  const e = EFFECTS.find(([k, label]) => k.toLowerCase() === q || norm(label).replace(/ /g, '') === q);
  return e ? [{ cmd: 'lightFx', fx: e[0] }] : null;
}
// A scene device (by its place in allScenes, or its name): a mood, or a lighting scene.
export function sceneCmds(s, which) {
  const list = sceneEntries(s);
  const e = typeof which === 'number' ? list[which] : list.find(x => norm(x.name) === norm(which));
  if (!e) return null;
  if (e.mood) return [{ cmd: 'mood', ...(e.id ? { id: e.id } : { name: e.name }) }];
  return lightSceneCmds(s, e.index);
}
// The dial lights' own scene setting: lighting scenes only (by place in s.scenes, or name).
export function lightSceneCmds(s, which) {
  const list = s.scenes || [];
  const i = typeof which === 'number' ? which : list.findIndex(n => norm(n) === norm(which));
  if (i < 0 || i >= list.length) return null;
  return [{ cmd: 'lightScene', ...(s.sceneIds?.[i] ? { id: s.sceneIds[i] } : { index: i }) }];
}
