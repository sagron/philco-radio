// Link codes: the second thing linking asks for, after the link password. An admin taps "Get a
// link code" in the radio's settings; the radio shows an 8-character code for 10 minutes and puts
// only its SHA-256 in its shadow ("pair": {h, exp}). So the password alone (a leaked link, a
// forwarded email) can't link anything: you also have to be signed in to the radio as an admin.
// Each code works once, and 5 tries at it (right or wrong) use it up. The radio clears the code
// when the Lambda function tells it an assistant linked.
import { createHash, timingSafeEqual } from 'node:crypto';

export const MAX_TRIES = 5;
// The radio's alphabet (src/cloud.cpp): no 0/O, 1/I/L, so a typed code is easy to get right.
export const normalize = code => String(code || '').toUpperCase().replace(/[^A-Z0-9]/g, '');
export const hash = code => createHash('sha256').update(normalize(code)).digest('hex');

// Default store: the codes table (key "jti", TTL "exp").
let store = null;
async function ddb() {
  if (store) return store;
  const sdk = await import('@aws-sdk/client-dynamodb');
  const c = new sdk.DynamoDBClient(process.env.CODES_REGION ? { region: process.env.CODES_REGION } : {});
  const TableName = process.env.CODES_TABLE;
  store = {
    // Counts one try at the code whose hash is h; false once it has had MAX_TRIES.
    async tryOnce(h, exp) {
      if (!TableName) return false;
      try {
        await c.send(new sdk.UpdateItemCommand({
          TableName, Key: { jti: { S: `pairtry#${h}` } },
          UpdateExpression: 'ADD n :one SET #e = :exp',
          ConditionExpression: 'attribute_not_exists(n) OR n < :max',
          ExpressionAttributeNames: { '#e': 'exp' },
          ExpressionAttributeValues: { ':one': { N: '1' }, ':max': { N: String(MAX_TRIES) }, ':exp': { N: String(Math.floor(exp) + 3600) } },
        }));
        return true;
      } catch (e) {
        if (e.name !== 'ConditionalCheckFailedException') console.log('pair try failed:', e.name || e.message);
        return false;
      }
    },
    // Marks the code used; true only the first time.
    async useOnce(h, exp) {
      if (!TableName) return false;
      try {
        await c.send(new sdk.PutItemCommand({
          TableName, Item: { jti: { S: `pairused#${h}` }, exp: { N: String(Math.floor(exp) + 3600) } },
          ConditionExpression: 'attribute_not_exists(jti)',
        }));
        return true;
      } catch (e) {
        if (e.name !== 'ConditionalCheckFailedException') console.log('pair use failed:', e.name || e.message);
        return false;
      }
    },
  };
  return store;
}
export function useStore(s) { store = s; }

// pair = the radio's current {h, exp} (from its shadow), or nothing. Returns '' when the code is
// right (and spends it), otherwise why not, for the link page.
export async function check(code, pair, now = Date.now() / 1000) {
  const h = String(pair?.h || ''), exp = Number(pair?.exp) || 0;
  if (!/^[0-9a-f]{64}$/.test(h) || exp < now) return 'Get a link code in the radio\'s settings (Alexa & Google) first. Codes last 10 minutes.';
  const s = await ddb();
  if (!(await s.tryOnce(h, exp))) return 'Too many tries at that code. Get a new one in the radio\'s settings.';
  const got = Buffer.from(hash(code), 'hex'), want = Buffer.from(h, 'hex');
  if (normalize(code).length !== 8 || !timingSafeEqual(got, want)) return 'That link code isn\'t right. Check the radio\'s settings.';
  if (!(await s.useOnce(h, exp))) return 'That code was already used. Get a new one in the radio\'s settings.';
  return '';
}
