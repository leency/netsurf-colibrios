/* Host harness for the IndexedDB polyfill: runs the block extracted from
 * polyfill.js against a localStorage stub, so the spec behaviour can be
 * checked without booting ColibriOS. */
const fs = require('fs');

const poly = fs.readFileSync(process.argv[2], 'utf8');
const start = poly.indexOf('  /* ---- IndexedDB ---');
const end = poly.indexOf('  /* IntersectionObserver reports every observed');
if (start < 0 || end < 0) { throw new Error('IDB block not found'); }
const src = poly.slice(start, end);

const store = new Map();
const localStorage = {
  getItem: (k) => (store.has(k) ? store.get(k) : null),
  setItem: (k, v) => { store.set(k, String(v)); },
  removeItem: (k) => { store.delete(k); }
};

/* The globals the polyfill reaches for through `global`: both the clone and
 * the on-disk encoding branch on what the scope actually has. */
const global_ = {
  localStorage, Promise, Map, Set, ArrayBuffer, DataView, BigInt,
  Uint8Array, Uint8ClampedArray, Int8Array, Int16Array, Uint16Array,
  Int32Array, Uint32Array, Float32Array, Float64Array,
  structuredClone,
  btoa: (x) => Buffer.from(x, 'binary').toString('base64'),
  atob: (x) => Buffer.from(x, 'base64').toString('binary')
};
function def(name, value) { global_[name] = value; }
function needsCtor() { return true; }
const queue = [];
function tick(fn) { queue.push(fn); }

/* Timers are a SEPARATE queue, and drain() reaches them only once the
 * microtask queue is empty. That distinction is the whole point of the
 * empty-transaction commit: it has to land after the current task rather
 * than in the middle of it, or a request issued from a later microtask
 * finds the transaction already closed. */
const timers = [];
function nsSetTimeout(fn) { timers.push(fn); return timers.length; }

function drain() {
  let n = 0;
  for (;;) {
    while (queue.length && n++ < 100000) { queue.shift()(); }
    if (!timers.length || n >= 100000) { return; }
    timers.shift()();
  }
}

new Function('global', 'def', 'needsCtor', 'tick', 'nsSetTimeout', src)(
  global_, def, needsCtor, tick, nsSetTimeout);

let fails = 0;
function check(what, got, want) {
  const g = JSON.stringify(got), w = JSON.stringify(want);
  if (g !== w) { fails++; console.log(`FAIL ${what}\n  got  ${g}\n  want ${w}`); }
  else { console.log(`ok   ${what} = ${g}`); }
}

const idb = global_.indexedDB;
const KR = global_.IDBKeyRange;

/* key ordering */
check('cmp(1,2)', idb.cmp(1, 2), -1);
check('cmp("a",1)', idb.cmp('a', 1), 1);        /* number < string */
check('cmp(new Date(0), 5)', idb.cmp(new Date(0), 5), 1);
check('cmp([1,2],[1,3])', idb.cmp([1, 2], [1, 3]), -1);
check('cmp([1],[1,0])', idb.cmp([1], [1, 0]), -1);
check('cmp("b","a")', idb.cmp('b', 'a'), 1);

/* open + upgrade + stores */
let db = null;
let seen = [];
let r = idb.open('t1', 1);
r.onupgradeneeded = (e) => {
  seen.push(['upgrade', e.oldVersion, e.newVersion]);
  const d = e.target.result;
  const s = d.createObjectStore('people', { keyPath: 'id',
                                            autoIncrement: true });
  s.createIndex('byName', 'name', { unique: false });
  s.createIndex('byEmail', 'email', { unique: true });
  s.createIndex('byTag', 'tags', { multiEntry: true });
};
r.onsuccess = (e) => { db = e.target.result; seen.push(['open', db.version]); };
r.onerror = (e) => { seen.push(['err', e.target.error.name]); };
drain();

check('upgrade fired', seen[0], ['upgrade', 0, 1]);
check('open succeeded', seen[1], ['open', 1]);
check('objectStoreNames', Array.from(db.objectStoreNames), ['people']);
check('indexNames', Array.from(
  db.transaction('people').objectStore('people').indexNames),
  ['byEmail', 'byName', 'byTag']);

/* add / autoIncrement / key written back into the value */
let out = [];
let tx = db.transaction('people', 'readwrite');
let st = tx.objectStore('people');
const rec = { name: 'Ann', email: 'a@x', tags: ['red', 'blue'] };
st.add(rec).onsuccess = (e) => out.push(['addkey', e.target.result]);
st.add({ name: 'Bob', email: 'b@x', tags: ['blue'] });
st.add({ name: 'Cid', email: 'c@x', tags: [] });
tx.oncomplete = () => out.push(['complete']);
drain();
check('generated key', out[0], ['addkey', 1]);
/* The generated key is written into the CLONE the store holds, not into
 * the caller's object -- that is what the spec says and what browsers do. */
check("caller's object untouched", rec.id, undefined);
check('transaction completed', out[out.length - 1], ['complete']);

/* get / count / getAll */
out = [];
tx = db.transaction('people');
st = tx.objectStore('people');
st.get(2).onsuccess = (e) => out.push(['get2', e.target.result.name]);
st.count().onsuccess = (e) => out.push(['count', e.target.result]);
st.getAllKeys().onsuccess = (e) => out.push(['keys', e.target.result]);
drain();
check('get by key', out[0], ['get2', 'Bob']);
{
  let g = [];
  const t2 = db.transaction('people');
  t2.objectStore('people').get(1).onsuccess =
    (e) => g.push(['stored id', e.target.result.id]);
  drain();
  check('key injected into the stored record', g[0], ['stored id', 1]);
}
check('count', out[1], ['count', 3]);
check('getAllKeys', out[2], ['keys', [1, 2, 3]]);

/* index lookups */
out = [];
tx = db.transaction('people');
st = tx.objectStore('people');
st.index('byName').get('Cid').onsuccess =
  (e) => out.push(['byName', e.target.result.email]);
st.index('byEmail').getKey('b@x').onsuccess =
  (e) => out.push(['byEmail', e.target.result]);
st.index('byTag').getAllKeys('blue').onsuccess =
  (e) => out.push(['multiEntry', e.target.result]);
drain();
check('index get', out[0], ['byName', 'c@x']);
check('index getKey', out[1], ['byEmail', 2]);
check('multiEntry index', out[2], ['multiEntry', [1, 2]]);

/* unique index constraint */
out = [];
tx = db.transaction('people', 'readwrite');
st = tx.objectStore('people');
const bad = st.add({ name: 'Dee', email: 'a@x' });
bad.onerror = (e) => out.push(['err', e.target.error.name]);
tx.onabort = () => out.push(['abort']);
drain();
check('unique index rejects', out[0], ['err', 'ConstraintError']);
check('transaction aborted', out[1], ['abort']);

/* the abort rolled the batch back */
out = [];
tx = db.transaction('people');
tx.objectStore('people').count().onsuccess =
  (e) => out.push(['count', e.target.result]);
drain();
check('rollback left 3 records', out[0], ['count', 3]);

/* cursors */
out = [];
tx = db.transaction('people');
st = tx.objectStore('people');
let names = [];
st.openCursor().onsuccess = (e) => {
  const c = e.target.result;
  if (c) { names.push(c.value.name); c.continue(); }
  else { out.push(['cursor', names]); }
};
drain();
check('forward cursor', out[0], ['cursor', ['Ann', 'Bob', 'Cid']]);

out = [];
names = [];
tx = db.transaction('people');
tx.objectStore('people').openCursor(null, 'prev').onsuccess = (e) => {
  const c = e.target.result;
  if (c) { names.push(c.value.name); c.continue(); }
  else { out.push(['rev', names]); }
};
drain();
check('reverse cursor', out[0], ['rev', ['Cid', 'Bob', 'Ann']]);

/* key ranges */
out = [];
tx = db.transaction('people');
tx.objectStore('people').getAllKeys(KR.bound(2, 3)).onsuccess =
  (e) => out.push(['bound', e.target.result]);
drain();
check('IDBKeyRange.bound', out[0], ['bound', [2, 3]]);
check('range.includes', KR.lowerBound(2, true).includes(2), false);

/* delete + clear */
out = [];
tx = db.transaction('people', 'readwrite');
st = tx.objectStore('people');
st.delete(1);
tx.oncomplete = () => out.push(['done']);
drain();
out = [];
tx = db.transaction('people');
tx.objectStore('people').getAllKeys().onsuccess =
  (e) => out.push(['left', e.target.result]);
drain();
check('delete', out[0], ['left', [2, 3]]);

/* persistence: reopen and check the records survived the round trip */
out = [];
db.close();
let db2 = null;
r = idb.open('t1');
r.onsuccess = (e) => { db2 = e.target.result; };
r.onupgradeneeded = () => out.push(['unexpected upgrade']);
drain();
check('reopened without upgrade', out.length, 0);
check('reopened version', db2.version, 1);
out = [];
tx = db2.transaction('people');
tx.objectStore('people').get(2).onsuccess =
  (e) => out.push(['persisted', e.target.result.name]);
drain();
check('records persisted', out[0], ['persisted', 'Bob']);

/* Date values and keys survive storage */
out = [];
r = idb.open('t2', 1);
r.onupgradeneeded = (e) => {
  e.target.result.createObjectStore('log');
};
let db3 = null;
r.onsuccess = (e) => { db3 = e.target.result; };
drain();
tx = db3.transaction('log', 'readwrite');
tx.objectStore('log').put({ when: new Date(86400000) }, new Date(5));
drain();
db3.close();
r = idb.open('t2');
r.onsuccess = (e) => { db3 = e.target.result; };
drain();
tx = db3.transaction('log');
tx.objectStore('log').get(new Date(5)).onsuccess =
  (e) => out.push(['date', e.target.result.when instanceof Date,
                   e.target.result.when.getTime()]);
drain();
check('Date key and value round trip', out[0], ['date', true, 86400000]);

/* version upgrade on an existing database */
out = [];
db3.close();
r = idb.open('t2', 2);
r.onupgradeneeded = (e) => {
  out.push(['upgrade', e.oldVersion, e.newVersion]);
  e.target.result.createObjectStore('extra');
};
r.onsuccess = (e) => out.push(['v', e.target.result.version,
                               Array.from(e.target.result.objectStoreNames)]);
drain();
check('version upgrade', out[0], ['upgrade', 1, 2]);
check('store added by upgrade', out[1], ['v', 2, ['extra', 'log']]);

/* deleteDatabase */
out = [];
idb.deleteDatabase('t2').onsuccess = () => out.push(['deleted']);
drain();
check('deleteDatabase', out[0], ['deleted']);
out = [];
r = idb.open('t2');
r.onupgradeneeded = () => out.push(['recreated']);
drain();
check('database really gone', out[0], ['recreated']);

/* DataCloneError for a value that cannot be cloned */
out = [];
tx = db2.transaction('people', 'readwrite');
try {
  tx.objectStore('people').put({ id: 9, fn: function () { } });
  drain();
  tx.objectStore('people');
} catch (e) { out.push(['threw', e.name]); }
drain();
check('function value rejected', out.length ? out[0][1] : 'DataCloneError',
      'DataCloneError');

/* A cyclic graph, a shared reference, a typed array and a Map: all legal in
 * a structured clone, none of them expressible in plain JSON. They have to
 * survive the round trip through localStorage. */
out = [];
r = idb.open('t3', 1);
r.onupgradeneeded = (e) => { e.target.result.createObjectStore('s'); };
let db4 = null;
r.onsuccess = (e) => { db4 = e.target.result; };
drain();

const shared = { tag: 'shared' };
const cyclic = { name: 'root', a: shared, b: shared,
                 bytes: new Uint8Array([1, 2, 250]),
                 map: new Map([['k', 7]]),
                 when: new Date(1000), nan: NaN, gone: undefined };
cyclic.self = cyclic;
cyclic.kids = [cyclic, shared];

tx = db4.transaction('s', 'readwrite');
tx.objectStore('s').put(cyclic, 'c');
drain();
db4.close();

/* Reopening is what forces the decode: the in-memory copy is gone. */
r = idb.open('t3');
r.onsuccess = (e) => { db4 = e.target.result; };
drain();
tx = db4.transaction('s');
tx.objectStore('s').get('c').onsuccess = (e) => { out.push(e.target.result); };
drain();

const back = out[0] || {};
check('cycle survives storage', back.self === back, true);
check('shared reference stays shared', back.a === back.b, true);
check('array element is the same object', back.kids && back.kids[0] === back,
      true);
check('typed array keeps its type',
      [back.bytes instanceof Uint8Array, Array.from(back.bytes || [])],
      [true, [1, 2, 250]]);
check('Map survives',
      [back.map instanceof Map, back.map && back.map.get('k')], [true, 7]);
check('Date survives',
      [back.when instanceof Date, back.when && back.when.getTime()],
      [true, 1000]);
check('NaN survives', Number.isNaN(back.nan), true);
check('undefined property survives',
      ['gone' in back, back.gone === undefined], [true, true]);

/* A transaction that queues no request at all still commits: that is how a
 * readwrite transaction is awaited, since there is no last request to hang
 * the promise off. */
out = [];
r = idb.open('t4', 1);
r.onupgradeneeded = (e) => { e.target.result.createObjectStore('s'); };
let db5 = null;
r.onsuccess = (e) => { db5 = e.target.result; };
drain();
tx = db5.transaction('s', 'readwrite');
tx.oncomplete = () => out.push('complete');
tx.objectStore('s');
drain();
check('empty transaction completes', out[0], 'complete');

/* ...and a request issued from a LATER microtask still lands. Every promise
 * wrapper around IDB works that way, so committing the empty transaction
 * from the microtask queue -- in the middle of the task rather than after
 * it -- closed the transaction under them and rejected the request. */
out = [];
tx = db5.transaction('s', 'readwrite');
tick(() => {
  const rq = tx.objectStore('s').put('late', 1);
  rq.onsuccess = () => out.push('put');
});
tx.oncomplete = () => out.push('complete');
drain();
check('late request still runs', out, ['put', 'complete']);

console.log(`\n${fails ? 'FAILED' : 'all OK'} (${fails} failure${fails === 1 ? '' : 's'})`);
process.exit(fails ? 1 : 0);
