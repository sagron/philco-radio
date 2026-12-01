// A radio's own internet name, <radio id>.r.<domain> (e.g. 9nm4vwa83j7u.r.shantyman.dev), pointing at
// its address on the home network, so it can have a real certificate and browsers stop warning.
// The radio makes its own key and runs Let's Encrypt itself; the service only writes the DNS
// records Let's Encrypt checks (the radio has no Cloudflare token, and can only touch its own name).
import { privateIp } from './netutil.mjs';
import * as cf from './cloudflare.mjs';
import { rate } from './registry.mjs';

const hour = () => Math.floor(Date.now() / 3600e3);
const ACME_VALUE = /^[A-Za-z0-9_-]{43}$/;  // a dns-01 value: base64url of a SHA-256

export async function radioDns(id, body) {
  let z;
  try { z = await cf.radioZone(); } catch (e) {
    console.log('radio names off:', e.message);
    return { status: 503, body: { error: 'Secure names aren\'t set up on this voice service.' } };
  }
  const name = await cf.radioName(id), challenge = `_acme-challenge.${name}`;
  try {
    switch (body.op) {
      case 'dns-name':
        return { status: 200, body: { name } };
      case 'dns-addr': {  // where the radio is now (a new DHCP address too)
        const ip = String(body.ip || '');
        if (!privateIp(ip)) return { status: 400, body: { error: 'That isn\'t a home-network address.' } };
        if (!(await rate(`dnsaddr#${id}#${hour()}`, 30, 3600))) return { status: 429, body: { error: 'Too many changes this hour.' } };
        await cf.setRecord('A', name, ip);
        return { status: 200, body: { name, ip } };
      }
      case 'dns-txt': {  // Let's Encrypt's check value
        const value = String(body.value || '');
        if (!ACME_VALUE.test(value)) return { status: 400, body: { error: 'That isn\'t a certificate check value.' } };
        if (!(await rate(`dnstxt#${id}#${hour()}`, 20, 3600))) return { status: 429, body: { error: 'Too many certificate checks this hour.' } };
        await cf.setRecord('TXT', challenge, `"${value}"`);
        return { status: 200, body: { name: challenge } };
      }
      case 'dns-untxt':
        await cf.removeRecords('TXT', challenge);
        return { status: 200, body: { ok: true } };
      case 'dns-forget':  // the radio is being reset or given away: its name goes
        await cf.removeRecords('A', name);
        await cf.removeRecords('TXT', challenge);
        return { status: 200, body: { ok: true } };
    }
  } catch (e) {
    console.log('radio dns failed:', e.message);
    return { status: 502, body: { error: 'Cloudflare didn\'t take the change. Try again later.' } };
  }
  return { status: 400, body: { error: 'Unknown request.' } };
}
