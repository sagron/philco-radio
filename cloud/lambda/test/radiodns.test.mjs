import { test, beforeEach } from 'node:test';
import assert from 'node:assert/strict';
import { useMemory } from '../store.mjs';
import * as reg from '../registry.mjs';
import { useCloudflare } from '../cloudflare.mjs';

const CSR = '-----BEGIN CERTIFICATE REQUEST-----\nMIIBfake\n-----END CERTIFICATE REQUEST-----\n';
let recs, calls;
beforeEach(() => {
  useMemory();
  reg.useIot({ async createRadio(thing) { return { pem: '-----BEGIN CERTIFICATE-----\nX\n-----END CERTIFICATE-----', arn: 'arn:cert/' + thing }; } });
  Object.assign(process.env, { IOT_ENDPOINT: 'x-ats.iot.us-east-1.amazonaws.com', RADIO_POLICY: 'p', RADIO_DOMAIN: 'shantyman.app' });
  recs = []; calls = [];
  useCloudflare(async (method, path, body) => {
    calls.push(`${method} ${path.split('?')[0]}`);
    if (path.startsWith('/zones?')) return [{ id: 'z1', name: 'shantyman.app' }];
    const q = new URLSearchParams(path.split('?')[1] || '');
    if (method === 'GET') return recs.filter(r => r.type === q.get('type') && r.name === q.get('name'));
    if (method === 'POST') { recs.push({ id: 'r' + recs.length, ...body }); return {}; }
    if (method === 'PUT') { const id = path.split('/').pop(); Object.assign(recs.find(r => r.id === id), body); return {}; }
    if (method === 'DELETE') { const id = path.split('/').pop(); recs = recs.filter(r => r.id !== id); return {}; }
  });
});
const radio = async () => (await reg.register({ csr: CSR, fw: 'v1' }, '1.2.3.4')).body;
const op = (r, o, extra = {}) => reg.radioApi({ radio: r.radio, secret: r.secret, op: o, ...extra });

test('a radio gets its own name and points it at its home address', async () => {
  const r = await radio();
  assert.deepEqual((await op(r, 'dns-name')).body, { name: `${r.radio}.r.shantyman.app` });
  assert.equal((await op(r, 'dns-addr', { ip: '192.168.1.42' })).status, 200);
  assert.deepEqual(recs.map(x => [x.type, x.name, x.content, x.proxied]), [['A', `${r.radio}.r.shantyman.app`, '192.168.1.42', false]]);
  await op(r, 'dns-addr', { ip: '192.168.1.77' });  // a new DHCP address: the same record, changed
  assert.deepEqual(recs.map(x => x.content), ['192.168.1.77']);
  assert.equal((await op(r, 'dns-addr', { ip: '8.8.8.8' })).status, 400, 'only home-network addresses');
});

test('certificate check records: only well-formed values, only under its own name, removed after', async () => {
  const r = await radio(), v = 'a'.repeat(43);
  assert.equal((await op(r, 'dns-txt', { value: v })).status, 200);
  assert.deepEqual(recs.map(x => [x.type, x.name, x.content]), [['TXT', `_acme-challenge.${r.radio}.r.shantyman.app`, `"${v}"`]]);
  assert.equal((await op(r, 'dns-txt', { value: 'evil" ; other' })).status, 400);
  await op(r, 'dns-untxt');
  assert.deepEqual(recs, []);
});

test('only the radio itself, with its secret', async () => {
  const r = await radio();
  assert.equal((await reg.radioApi({ radio: r.radio, secret: 'wrong', op: 'dns-addr', ip: '192.168.1.5' })).status, 401);
  assert.equal(recs.length, 0);
});

test('the service never touches names outside the radios\' corner', async () => {
  const cf = await import('../cloudflare.mjs');
  for (const n of ['shantyman.app', 'scapes.shantyman.app', 'www.shantyman.app', 'abcdefgh12.shantyman.app', '_acme-challenge.shantyman.app', 'x.abcdefgh12.r.shantyman.app'])
    await assert.rejects(cf.setRecord('A', n, '192.168.1.2'), /not a radio name/, n);
  await assert.rejects(cf.removeRecords('TXT', '_acme-challenge.find.shantyman.app'), /not a radio name/);
  await assert.rejects(cf.radioName('scapes'), /not a radio id/);
  assert.equal(recs.length, 0);
});

test('a radio being reset takes its name with it', async () => {
  const r = await radio();
  await op(r, 'dns-addr', { ip: '192.168.1.42' });
  await op(r, 'dns-txt', { value: 'b'.repeat(43) });
  assert.equal(recs.length, 2);
  assert.equal((await op(r, 'dns-forget')).status, 200);
  assert.deepEqual(recs, []);
});
