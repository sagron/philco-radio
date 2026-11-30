import { test, beforeEach } from 'node:test';
import assert from 'node:assert/strict';
import { useMemory } from '../store.mjs';
import * as find from '../find.mjs';
import { handler } from '../index.mjs';

beforeEach(() => useMemory());
const call = (path, ip, body) => handler({ rawPath: path, requestContext: { http: { method: body ? 'POST' : 'GET', sourceIp: ip } }, body: body ? JSON.stringify(body) : undefined });

test('only private addresses', () => {
  for (const a of ['192.168.1.42', '10.0.0.5', '172.16.3.4', '172.31.255.1']) assert.ok(find.privateIp(a), a);
  for (const a of ['8.8.8.8', '172.32.0.1', '192.168.1.0', '192.168.1.255', 'evil.com', '192.168.1.300', '']) assert.ok(!find.privateIp(a), a);
});

test('a radio announces; a phone behind the same connection finds it, others don\'t', async () => {
  assert.equal((await call('/announce', '1.2.3.4', { ip: '192.168.1.42', id: 'a1b2c3d4e5f6' })).statusCode, 200);
  assert.equal((await call('/announce', '1.2.3.4', { ip: 'phish.example', id: 'a1b2c3d4e5f6' })).statusCode, 400);
  const mine = await call('/find', '1.2.3.4');
  assert.match(mine.body, /https:\/\/192\.168\.1\.42\//);
  assert.equal(mine.headers['x-frame-options'], 'DENY');
  const theirs = await call('/find', '5.6.7.8');
  assert.match(theirs.body, /No radio found/);
  assert.doesNotMatch(theirs.body, /192\.168\.1\.42/);
});

test('the same radio moving address shows once, at its newest address', async () => {
  await find.announce({ ip: '192.168.1.42', id: 'a1b2c3d4e5f6' }, '1.2.3.4');
  await find.announce({ ip: '192.168.1.77', id: 'a1b2c3d4e5f6' }, '1.2.3.4');
  await find.announce({ ip: '10.0.0.9', id: 'ffffeeee0000' }, '1.2.3.4');
  assert.deepEqual((await find.found('1.2.3.4')).sort(), ['10.0.0.9', '192.168.1.77']);
});

test('a radio can take itself off at once', async () => {
  await find.announce({ ip: '192.168.1.42', id: 'a1b2c3d4e5f6' }, '1.2.3.4');
  assert.equal((await find.announce({ id: 'a1b2c3d4e5f6', forget: true }, '1.2.3.4')).status, 200);
  assert.deepEqual(await find.found('1.2.3.4'), []);
});

test('behind CloudFront the viewer address counts only with the origin secret', async () => {
  const { clientIp } = await import('../index.mjs');
  const ev = headers => ({ headers, requestContext: { http: { sourceIp: '130.176.0.1' } } });
  delete process.env.ORIGIN_SECRET;
  assert.equal(clientIp(ev({ 'cloudfront-viewer-address': '1.2.3.4:5555' })), '130.176.0.1', 'no secret set: never trusted');
  process.env.ORIGIN_SECRET = 's3cret-value';
  assert.equal(clientIp(ev({ 'cloudfront-viewer-address': '1.2.3.4:5555' })), '130.176.0.1', 'no secret header: a forged claim');
  assert.equal(clientIp(ev({ 'cloudfront-viewer-address': '1.2.3.4:5555', 'x-origin-verify': 'wrong' })), '130.176.0.1');
  assert.equal(clientIp(ev({ 'cloudfront-viewer-address': '1.2.3.4:5555', 'x-origin-verify': 's3cret-value' })), '1.2.3.4');
  assert.equal(clientIp(ev({ 'cloudfront-viewer-address': '[2001:db8::1]:443', 'x-origin-verify': 's3cret-value' })), '2001:db8::1');
  delete process.env.ORIGIN_SECRET;
});
