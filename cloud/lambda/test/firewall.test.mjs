// The Cloudflare firewall (cloud/edge/setup.sh.in) only lets through the voice service's own
// addresses on api.shantyman.app, each with its method. Add an address to index.mjs without adding
// it to the rule and it would be blocked in production: this test fails first.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

const here = new URL('.', import.meta.url);
const index = readFileSync(new URL('../index.mjs', here), 'utf8').replace(/^\s*\/\/.*$/gm, '');  // comments aside
const setup = readFileSync(new URL('../../edge/setup.sh.in', here), 'utf8');

// Routes in index.mjs: `if (path === '/x' && method === 'POST')` or `if (path === '/x')` (any method).
const routes = [...index.matchAll(/path === '([^']+)'(?:\s*&&\s*method === '([A-Z]+)')?/g)].map(m => ({ path: m[1], method: m[2] || 'GET' }));
// The rule: POSTS='"/a" "/b"' and the GET list inside the api rule's expression.
const posts = [...(/^POSTS='([^']*)'/m.exec(setup) || [, ''])[1].matchAll(/"([^"]+)"/g)].map(m => m[1]);
const getList = /http\.request\.method in \{\\"GET\\" \\"HEAD\\"\} and http\.request\.uri\.path in \{([^}]*)\}/.exec(setup);
const gets = getList ? [...getList[1].matchAll(/\\"([^"\\]+)\\"/g)].map(m => m[1]) : [];

test('the firewall rule lists every voice-service address', () => {
  assert.ok(routes.length >= 8, 'found the routes in index.mjs');
  assert.ok(posts.length && gets.length, 'found the lists in setup.sh.in');
  for (const r of routes) {
    const list = r.method === 'POST' ? posts : gets;
    assert.ok(list.includes(r.path), `${r.method} ${r.path} is handled by index.mjs but blocked by the firewall: add it to the api rule in cloud/edge/setup.sh.in (POSTS or the GET list), rebuild with bundle.py and rerun cf-setup.sh`);
  }
});

test('the rule lets nothing through that the voice service does not handle', () => {
  const known = new Set(routes.map(r => r.path));
  for (const p of [...posts, ...gets]) assert.ok(known.has(p), `${p} is open in the firewall but index.mjs has no route for it`);
});
