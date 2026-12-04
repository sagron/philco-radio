// The demo radio: a pretend radio for Amazon's and Google's certification reviewers, so they
// never get the real one. Linking with REVIEW_CODE (instead of a code from a radio) gives tokens
// marked as demo; requests with those tokens see and change only this radio. It is always
// online, plays nothing, and remembers its state in the codes table (one item, key "demo-radio")
// so a reviewer who turns it off then asks Alexa sees it off. Removing REVIEW_CODE from the
// function's settings ends every demo link at once.
import * as M from './model.mjs';

export const enabled = () => !!process.env.REVIEW_CODE;
const KEY = 'demo-radio';

// The demo has the radio's own built-in lighting scenes and moods (src/light_scenes.cpp,
// src/moods.cpp), in the same order. A mood is applied as a real radio applies it: the radio on,
// then its lighting scene, sound profile, volume, sleep timer and music (a genre plays as internet
// radio, "radio" goes back to the dial).
export const SCENES = ['Classic', 'Warm glow', 'Night', 'Nightlight', 'Fireside', 'Party', 'Rainbow', 'Velvet', 'Christmas', 'Hanukkah',
  'New Year', 'Valentine', 'Shamrock', 'Fireworks', 'Halloween', 'Cinema', 'Harvest'];
// [name, scene, music, value, profile, volume (-1 = leave), sleep minutes]; music 'tv' = the TV input,
// 'off' = lights only (the radio turns off and the scene is its off look)
export const MOODS = [
  ['Classic', 'Classic', 'radio', '', 'Vintage', -1, 0],
  ['Party', 'Rainbow', 'genre', 'dance', 'Music', 60, 0],
  ['Dinner', 'Warm glow', 'genre', 'jazz', 'Music', 30, 0],
  ['Bedtime', 'Night', 'genre', 'ambient', '', 18, 30],
  ['Nightlight', 'Nightlight', 'off', '', '', -1, 0],
  ['Romantic', 'Velvet', 'genre', 'rnb', 'Music', 28, 60],
  ['Movie', 'Cinema', 'tv', '', 'Voice', 40, 0],
  ['Christmas', 'Christmas', 'genre', 'christmas', 'Music', 35, 0],
  ['Hanukkah', 'Hanukkah', 'genre', 'jewish', 'Music', 32, 0],
  ["New Year's Eve", 'New Year', 'genre', 'party', 'Music', 60, 0],
  ["Valentine's Day", 'Valentine', 'genre', 'love songs', 'Music', 28, 0],
  ["St. Patrick's Day", 'Shamrock', 'genre', 'irish', 'Music', 45, 0],
  ['Fourth of July', 'Fireworks', 'genre', 'americana', 'Music', 50, 0],
  ['Halloween', 'Halloween', 'genre', 'halloween', 'Music', 40, 0],
  ['Thanksgiving', 'Harvest', 'genre', 'acoustic', 'Music', 30, 0],
];
const norm = t => String(t || '').trim().toLowerCase();
// The demo's state after one mood (unknown name: unchanged).
export function applyMood(s, name) {
  const m = MOODS.find(x => norm(x[0]) === norm(name));
  if (!m) return s;
  const [, scene, music, value, profile, volume, sleep] = m;
  const cmds = [{ cmd: 'power', on: music !== 'off' }];
  const si = (s.scenes || []).findIndex(n => norm(n) === norm(scene));
  if (si >= 0) cmds.push({ cmd: 'lightScene', index: si });
  if (music === 'off') return M.predict(s, cmds);
  const pi = profile ? (s.profiles || []).findIndex(n => norm(n) === norm(profile)) : -1;
  if (pi >= 0) cmds.push({ cmd: 'profile', index: pi });
  if (volume >= 0) cmds.push({ cmd: 'volume', value: volume });
  if (sleep > 0) cmds.push({ cmd: 'sleep', minutes: sleep });
  // "radio": the dial on the band last used (known from the frequency left on it).
  if (music === 'radio') cmds.push({ cmd: 'source', name: M.BANDS.includes(s.src) ? s.src : s.khz < 2000 ? 'AM' : s.khz < 30000 ? 'SW' : 'FM' });
  const n = M.predict(s, cmds);
  if (music === 'genre') return { ...n, src: 'INTERNET', station: value.replace(/\b\w/g, c => c.toUpperCase()), playing: true };
  if (music === 'tv') return n.tv ? { ...n, src: 'TV', station: '', playing: true } : n;
  if (music === 'radio') { const st = (n.stations || []).find(v => v.b === n.src && v.k === n.khz); return { ...n, station: st ? st.n : n.station }; }
  return n;
}
// Commands → the demo's next state (moods expanded as above).
export const step = (s, cmds) => cmds.reduce((st, c) => (c.cmd === 'mood' ? applyMood(st, c.name) : M.predict(st, [c])), s);

export const initial = () => ({
  name: 'Shantyman', power: true, volume: 30, muted: false, src: 'FM', khz: 97300, station: 'Classic FM', playing: false,
  profile: 0, profiles: ['Vintage', 'Music', 'Voice', 'Late night'], treble: 0, bass: 0, subOn: true, sleepMin: 0, lights: 70,
  stations: [{ n: 'Classic FM', b: 'FM', k: 97300, f: 1 }, { n: 'News Talk', b: 'AM', k: 780, f: 1 }, { n: 'Jazz 88', b: 'FM', k: 88100, f: 1 }],
  inet: ['World News', 'Indie Mix'],
  dialHex: '#ff8040', fx: 'steady', drawerOn: false, drawerPct: 60, drawerHex: '#ffffff',
  backN: 30, backName: 'Back-wall glow', backOn: true, backPct: 47, backHex: '#ffb060',
  // Its extra lights are on the radio itself: a small lamp on top, and an LED-lit disco ball.
  z2N: 1, z2Name: 'Top lamp', z2On: true, z2Pct: 60, z2Hex: '#ffd090',
  z3N: 12, z3Name: 'Disco ball', z3On: false, z3Pct: 80, z3Hex: '#ffffff',
  tv: true,  // the demo has a TV input, so reviewers see the TV source and the Movie mood at work
  scenes: [...SCENES], scene: 0,
  moods: MOODS.map(m => m[0]),
});

// Storage is swappable for tests.
let store = null;
async function ddb() {
  if (store) return store;
  const sdk = await import('@aws-sdk/client-dynamodb');
  const c = new sdk.DynamoDBClient(process.env.CODES_REGION ? { region: process.env.CODES_REGION } : {});
  const TableName = process.env.CODES_TABLE;
  store = {
    async get() {
      if (!TableName) return null;
      const r = await c.send(new sdk.GetItemCommand({ TableName, Key: { jti: { S: KEY } }, ConsistentRead: true }));
      return r.Item?.state?.S ? JSON.parse(r.Item.state.S) : null;
    },
    async put(s) {
      if (!TableName) return;
      await c.send(new sdk.PutItemCommand({ TableName, Item: { jti: { S: KEY }, state: { S: JSON.stringify(s) } } }));
    },
  };
  return store;
}
export function useStore(s) { store = s; }

async function load() {
  // The scene and mood lists are always the built-in ones (a demo saved with older lists gets them;
  // the first three scenes kept their places).
  try { const s = await (await ddb()).get(); return s ? { ...s, tv: true, scenes: [...SCENES], moods: MOODS.map(m => m[0]) } : initial(); }
  catch (e) { console.log('demo load failed:', e.name || e.message); return initial(); }
}

// The same shape as the real radio's deps (see index.mjs).
export function deps(verify) {
  return {
    verify,
    version: 'demo',
    getState: async () => ({ state: await load(), online: true }),
    async send(cmds) {
      const next = step(await load(), cmds);
      try { await (await ddb()).put(next); } catch (e) { console.log('demo save failed:', e.name || e.message); }
    },
  };
}
