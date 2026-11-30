// The few storage operations the voice service needs, on one DynamoDB table (CODES_TABLE: string
// key "jti", TTL attribute "exp"). A memory version stands in for it in tests (useMemory()).
//
// Items (jti → fields):
//   radio#<id>        a registered radio: secret hash, certificate, its links {linkId: {...}}
//   link#<id>         one account link from Alexa or Google: radios {radioId: {acct, prof, name}}
//   code#<sha256>     a link code a radio is showing: radio, acct, prof, name, exp
//   rate#<key>        a counter for one time window, with exp
//   <32 hex>          a spent OAuth authorization code (oauth.mjs useCodeOnce)
//   demo-radio        the reviewers' pretend radio's state (demo.mjs)

let impl = null;

export function useMemory() {
  const m = new Map();
  const live = k => { const v = m.get(k); return v && (!v.exp || v.exp > Date.now() / 1000) ? v : undefined; };
  impl = {
    async get(k) { const v = live(k); return v ? structuredClone(v) : null; },
    async put(k, v, { ifAbsent } = {}) { if (ifAbsent && live(k)) return false; m.set(k, structuredClone(v)); return true; },
    async take(k) { const v = live(k); m.delete(k); return v ? structuredClone(v) : null; },
    async count(k, max, exp) { const v = live(k) || { n: 0, exp }; if (v.n >= max) return false; v.n++; m.set(k, v); return true; },
    async setIn(k, field, key, value) { const v = live(k); if (!v) return false; (v[field] ||= {})[key] = value; return true; },
    async dropIn(k, field, key) { const v = live(k); if (!v) return null; delete (v[field] || {})[key]; return structuredClone(v); },
    async patch(k, fields) { const v = live(k); if (!v) return false; Object.assign(v, fields); return true; },
    dump: () => m,
  };
  return impl;
}

function dynamo() {
  let c, sdk;
  const T = () => process.env.CODES_TABLE;
  const client = async () => {
    sdk ||= await import('@aws-sdk/client-dynamodb');
    c ||= new sdk.DynamoDBClient(process.env.CODES_REGION ? { region: process.env.CODES_REGION } : {});
    return c;
  };
  // Values are stored as one JSON string ("v") next to the key and TTL, so items stay simple.
  const enc = (k, v) => ({ jti: { S: k }, v: { S: JSON.stringify(v) }, ...(v.exp ? { exp: { N: String(Math.floor(v.exp)) } } : {}) });
  const dec = it => (it?.v?.S ? JSON.parse(it.v.S) : null);
  const failed = e => e.name === 'ConditionalCheckFailedException' || e.name === 'TransactionCanceledException';
  const self = {
    async get(k) {
      const db = await client();
      const r = await db.send(new sdk.GetItemCommand({ TableName: T(), Key: { jti: { S: k } }, ConsistentRead: true }));
      const v = dec(r.Item);
      return v && (!v.exp || v.exp > Date.now() / 1000) ? v : null;
    },
    async put(k, v, { ifAbsent } = {}) {
      const db = await client();
      try {
        await db.send(new sdk.PutItemCommand({ TableName: T(), Item: enc(k, v), ...(ifAbsent ? { ConditionExpression: 'attribute_not_exists(jti)' } : {}) }));
        return true;
      } catch (e) { if (failed(e)) return false; throw e; }
    },
    // Removes and returns an item, once: of two callers at the same moment only one gets it.
    async take(k) {
      const db = await client();
      try {
        const r = await db.send(new sdk.DeleteItemCommand({ TableName: T(), Key: { jti: { S: k } }, ConditionExpression: 'attribute_exists(jti)', ReturnValues: 'ALL_OLD' }));
        const v = dec(r.Attributes);
        return v && (!v.exp || v.exp > Date.now() / 1000) ? v : null;
      } catch (e) { if (failed(e)) return null; throw e; }
    },
    // One more in a counter; false once it has reached max (it then stays there until exp).
    async count(k, max, exp) {
      const db = await client();
      try {
        await db.send(new sdk.UpdateItemCommand({
          TableName: T(), Key: { jti: { S: k } },
          UpdateExpression: 'ADD n :one SET #e = if_not_exists(#e, :exp)',
          ConditionExpression: 'attribute_not_exists(n) OR n < :max',
          ExpressionAttributeNames: { '#e': 'exp' },
          ExpressionAttributeValues: { ':one': { N: '1' }, ':max': { N: String(max) }, ':exp': { N: String(Math.floor(exp)) } },
        }));
        return true;
      } catch (e) { if (failed(e)) return false; throw e; }
    },
    // Read-modify-write on one item's JSON, guarded by its previous contents, retried on a race.
    async _edit(k, fn) {
      const db = await client();
      for (let i = 0; i < 5; i++) {
        const r = await db.send(new sdk.GetItemCommand({ TableName: T(), Key: { jti: { S: k } }, ConsistentRead: true }));
        if (!r.Item) return null;
        const before = r.Item.v.S, v = JSON.parse(before);
        fn(v);
        try {
          await db.send(new sdk.PutItemCommand({ TableName: T(), Item: enc(k, v), ConditionExpression: 'v = :before', ExpressionAttributeValues: { ':before': { S: before } } }));
          return v;
        } catch (e) { if (!failed(e)) throw e; }
      }
      throw new Error('busy');
    },
    async setIn(k, field, key, value) { return !!(await self._edit(k, v => { (v[field] ||= {})[key] = value; })); },
    async dropIn(k, field, key) { return self._edit(k, v => { delete (v[field] || {})[key]; }); },
    async patch(k, fields) { return !!(await self._edit(k, v => Object.assign(v, fields))); },
  };
  return self;
}

export const store = () => (impl ||= dynamo());
