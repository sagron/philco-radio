// The demo radio: a pretend radio for Amazon's and Google's certification reviewers, so they
// never get the real one. Linking with REVIEW_CODE (instead of a code from a radio) gives tokens
// marked as demo; requests with those tokens see and change only this radio. It is always
// online, plays nothing, and remembers its state in the codes table (one item, key "demo-radio")
// so a reviewer who turns it off then asks Alexa sees it off. Removing REVIEW_CODE from the
// function's settings ends every demo link at once.
import * as M from './model.mjs';

export const enabled = () => !!process.env.REVIEW_CODE;
const KEY = 'demo-radio';

// The demo's moods, as a real radio would apply them: a mood turns the radio on and sets the
// lights, sound and music in one go. "Evening": Warm glow, the Vintage profile, volume 25, Classic FM.
const MOODS = {
  Evening: [{ cmd: 'power', on: true }, { cmd: 'lightScene', index: 1 }, { cmd: 'profile', index: 0 }, { cmd: 'volume', value: 25 },
    { cmd: 'source', name: 'FM' }, { cmd: 'tune', khz: 97300 }],
};
// A mood command → the commands it stands for (anything else passes through).
export const expand = cmds => cmds.flatMap(c => (c.cmd === 'mood' && MOODS[c.name] ? MOODS[c.name] : [c]));

export const initial = () => ({
  name: 'Shantyman', power: true, volume: 30, muted: false, src: 'FM', khz: 97300, station: 'Classic FM', playing: false,
  profile: 0, profiles: ['Vintage', 'Music', 'Voice', 'Late night'], treble: 0, bass: 0, subOn: true, sleepMin: 0, lights: 70,
  stations: [{ n: 'Classic FM', b: 'FM', k: 97300, f: 1 }, { n: 'News Talk', b: 'AM', k: 780, f: 1 }, { n: 'Jazz 88', b: 'FM', k: 88100, f: 1 }],
  inet: ['World News', 'Indie Mix'],
  dialHex: '#ff8040', fx: 'steady', drawerOn: false, drawerPct: 60, drawerHex: '#ffffff',
  backN: 30, backName: 'Back-wall glow', backOn: true, backPct: 47, backHex: '#ffb060',
  z2N: 24, z2Name: 'Shelf', z2On: false, z2Pct: 50, z2Hex: '#ffd090',
  scenes: ['Classic', 'Warm glow', 'Night'], scene: 0,
  moods: Object.keys(MOODS),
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
  // A demo saved before it had moods gets them (the rest of its state stays).
  try { const s = await (await ddb()).get(); return s ? { moods: initial().moods, ...s } : initial(); }
  catch (e) { console.log('demo load failed:', e.name || e.message); return initial(); }
}

// The same shape as the real radio's deps (see index.mjs).
export function deps(verify) {
  return {
    verify,
    version: 'demo',
    getState: async () => ({ state: await load(), online: true }),
    async send(cmds) {
      const next = M.predict(await load(), expand(cmds));
      try { await (await ddb()).put(next); } catch (e) { console.log('demo save failed:', e.name || e.message); }
    },
  };
}
