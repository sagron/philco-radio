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

test('the page shows the radio\'s .local name too, and only a plain name', async () => {
  await find.announce({ ip: '192.168.1.42', id: 'a1b2c3d4e5f6', local: 'shantyman-den' }, '1.2.3.4');
  await find.announce({ ip: '192.168.1.43', id: 'bbbbcccc0000', local: 'evil.com/"><script>' }, '1.2.3.4');
  const page = (await call('/find', '1.2.3.4')).body;
  assert.match(page, /https:\/\/shantyman-den\.local\//);
  assert.doesNotMatch(page, /evil|<script>/);
});

test('a radio drops off 2 hours after its last report', async () => {
  const real = Date.now;
  try {
    await find.announce({ ip: '192.168.1.42', id: 'a1b2c3d4e5f6' }, '1.2.3.4');
    Date.now = () => real() + 119 * 60e3;
    assert.deepEqual(await find.found('1.2.3.4'), ['192.168.1.42']);
    Date.now = () => real() + 121 * 60e3;
    assert.deepEqual(await find.found('1.2.3.4'), []);
  } finally { Date.now = real; }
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

test('through our Cloudflare Worker the visitor address counts only with the edge secret', async () => {
  const { clientIp } = await import('../index.mjs');
  const ev = headers => ({ headers, requestContext: { http: { sourceIp: '172.70.1.1' } } });
  delete process.env.EDGE_SECRET;
  assert.equal(clientIp(ev({ 'x-shantyman-client-ip': '1.2.3.4', 'x-shantyman-edge': 'x' })), '172.70.1.1', 'no secret set: never trusted');
  process.env.EDGE_SECRET = 'edge-secret-value';
  assert.equal(clientIp(ev({ 'x-shantyman-client-ip': '1.2.3.4' })), '172.70.1.1', 'a forged claim');
  assert.equal(clientIp(ev({ 'x-shantyman-client-ip': '1.2.3.4', 'x-shantyman-edge': 'wrong' })), '172.70.1.1');
  assert.equal(clientIp(ev({ 'x-shantyman-client-ip': '1.2.3.4', 'x-shantyman-edge': 'edge-secret-value' })), '1.2.3.4');
  assert.equal(clientIp(ev({ 'x-shantyman-client-ip': '2001:db8::1', 'x-shantyman-edge': 'edge-secret-value' })), '2001:db8::1');
  assert.equal(clientIp(ev({ 'x-shantyman-client-ip': '<script>', 'x-shantyman-edge': 'edge-secret-value' })), '172.70.1.1');
  delete process.env.EDGE_SECRET;
});

test('following one radio by id: only on its own connection, and only to a plain path', async () => {
  const id = '0123456789abcdef0123456789abcdef';
  await find.announce({ ip: '192.168.1.77', id }, '1.2.3.4');
  const ok = await call('/find/where?x', '1.2.3.4');
  const w = await handler({ rawPath: '/find/where', queryStringParameters: { id }, requestContext: { http: { method: 'GET', sourceIp: '1.2.3.4' } } });
  assert.deepEqual(JSON.parse(w.body), { ip: '192.168.1.77' });
  assert.equal(w.headers['access-control-allow-origin'], '*');
  const other = await handler({ rawPath: '/find/where', queryStringParameters: { id }, requestContext: { http: { method: 'GET', sourceIp: '9.9.9.9' } } });
  assert.deepEqual(JSON.parse(other.body), {});
  const go = await handler({ rawPath: '/find', queryStringParameters: { id, p: '/display.html' }, requestContext: { http: { method: 'GET', sourceIp: '1.2.3.4' } } });
  assert.equal(go.statusCode, 302);
  assert.equal(go.headers.location, 'https://192.168.1.77/display.html');
  const sneaky = await handler({ rawPath: '/find', queryStringParameters: { id, p: '//evil.example/x' }, requestContext: { http: { method: 'GET', sourceIp: '1.2.3.4' } } });
  assert.equal(sneaky.headers.location, 'https://192.168.1.77/');
  const wait = await handler({ rawPath: '/find', queryStringParameters: { id: 'ffffffffffffffffffffffffffffffff' }, requestContext: { http: { method: 'GET', sourceIp: '1.2.3.4' } } });
  assert.match(wait.body, /http-equiv="refresh"/);
  void ok;
});

test('a radio with its own name: links use the name, only on our domain', async () => {
  process.env.RADIO_DOMAIN = 'shantyman.app';
  const id = 'abcdefabcdefabcdefabcdefabcdefab';
  await find.announce({ ip: '192.168.1.42', id, name: '9nm4vwa83j7u.r.shantyman.app' }, '1.2.3.4');
  await find.announce({ ip: '192.168.1.43', id: 'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb', name: 'login.evil.example' }, '1.2.3.4');
  await find.announce({ ip: '192.168.1.44', id: 'cccccccccccccccccccccccccccccccc', name: 'scapesxxxxxx.shantyman.app' }, '1.2.3.4');
  assert.deepEqual(await find.where('cccccccccccccccccccccccccccccccc', '1.2.3.4'), { ip: '192.168.1.44' }, 'not outside the radios\' corner');
  assert.deepEqual(await find.where(id, '1.2.3.4'), { ip: '192.168.1.42', name: '9nm4vwa83j7u.r.shantyman.app' });
  assert.deepEqual(await find.where('bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb', '1.2.3.4'), { ip: '192.168.1.43' });
  const page = (await find.findPage('1.2.3.4')).html;
  assert.match(page, /href="https:\/\/9nm4vwa83j7u\.r\.shantyman\.app\/"/);
  assert.doesNotMatch(page, /evil/);
  delete process.env.RADIO_DOMAIN;
});

test('the Worker secret: wrong is refused, the previous one works during a change, direct calls are noted', async () => {
  const { via, clientIp } = await import('../index.mjs');
  const ev = h => ({ headers: h, requestContext: { http: { sourceIp: '172.70.1.1' } } });
  process.env.EDGE_SECRET = 'new-secret'; delete process.env.EDGE_SECRET_PREV;
  assert.equal(via(ev({ 'x-shantyman-edge': 'new-secret' })), 'edge');
  assert.equal(via(ev({ 'x-shantyman-edge': 'old-secret' })), 'bad');
  assert.equal(via(ev({})), 'direct');
  process.env.EDGE_SECRET_PREV = 'old-secret';
  assert.equal(via(ev({ 'x-shantyman-edge': 'old-secret' })), 'edge');
  assert.equal(clientIp(ev({ 'x-shantyman-edge': 'old-secret', 'x-shantyman-client-ip': '1.2.3.4' })), '1.2.3.4');
  delete process.env.EDGE_SECRET; delete process.env.EDGE_SECRET_PREV;
});
