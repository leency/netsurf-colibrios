/* Host check for the constructible EventTarget added to generics.js:
 * runs the real ceInstall() over a stub prototype map in node. */
const fs = require('fs');
const src = fs.readFileSync('../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/generics.js', 'utf8');

globalThis.document = {
  createElement: () => ({}),
  createEvent: () => ({ initEvent(){}, type: '' }),
};

const nativeCalls = [];
const mkproto = (name) => {
  const p = {};
  if (name === 'EventTarget') {
    p.addEventListener = function () { nativeCalls.push('add'); return 'native-add'; };
    p.removeEventListener = function () { nativeCalls.push('remove'); return 'native-remove'; };
    p.dispatchEvent = function () { nativeCalls.push('dispatch'); return 'native-dispatch'; };
  }
  return p;
};
const protos = {};
for (const n of ['EventTarget', 'Node', 'Element', 'Event', 'CustomEvent'])
  protos[n] = mkproto(n);
Object.setPrototypeOf(protos.Node, protos.EventTarget);
Object.setPrototypeOf(protos.Element, protos.Node);

/* Window init publishes a "Bad constructor" stub per interface. */
for (const n of Object.keys(protos)) {
  const stub = function () { throw new TypeError('Bad constructor'); };
  stub.prototype = protos[n];
  globalThis[n] = stub;
}

const NetSurf = (0, eval)(src + '; NetSurf');
NetSurf.ceInstall(protos, null);

let fails = 0;
const ok = (label, cond) => { console.log((cond ? 'ok   ' : 'FAIL ') + label); if (!cond) fails++; };

/* 1. bare construction */
const t = new EventTarget();
ok('new EventTarget() works', t && typeof t === 'object');
ok('instanceof EventTarget', t instanceof EventTarget);

let seen = 0;
const h = (e) => { seen++; ok('  listener sees the event', e.type === 'ping'); };
t.addEventListener('ping', h);
t.dispatchEvent({ type: 'ping' });
ok('listener fired once', seen === 1);
t.dispatchEvent({ type: 'ping' });
ok('listener fired again', seen === 2);
t.removeEventListener('ping', h);
t.dispatchEvent({ type: 'ping' });
ok('removeEventListener works', seen === 2);

/* duplicate registration is a no-op */
t.addEventListener('ping', h);
t.addEventListener('ping', h);
t.dispatchEvent({ type: 'ping' });
ok('duplicate listener registered once', seen === 3);
t.removeEventListener('ping', h);

/* once */
let onceSeen = 0;
t.addEventListener('boom', () => onceSeen++, { once: true });
t.dispatchEvent({ type: 'boom' });
t.dispatchEvent({ type: 'boom' });
ok('once fires exactly once', onceSeen === 1);

/* handleEvent objects */
let heSeen = 0;
const obj = { handleEvent() { heSeen++; } };
t.addEventListener('h', obj);
t.dispatchEvent({ type: 'h' });
ok('handleEvent object called', heSeen === 1);

/* target/currentTarget */
const ev = { type: 'tt' };
t.addEventListener('tt', function () { ok('  target is the event target', ev.target === t); });
t.dispatchEvent(ev);

/* 2. subclassing -- the hotels.com case */
class Bus extends EventTarget {
  constructor() { super(); this.tag = 'bus'; }
}
const b = new Bus();
ok('subclass constructs', b instanceof Bus && b instanceof EventTarget);
ok('subclass own state kept', b.tag === 'bus');
let busSeen = 0;
b.addEventListener('x', () => busSeen++);
b.dispatchEvent({ type: 'x' });
ok('subclass dispatch works', busSeen === 1);

/* a throwing listener does not stop the rest */
let after = 0;
b.addEventListener('t', () => { throw new Error('nope'); });
b.addEventListener('t', () => after++);
b.dispatchEvent({ type: 't' });
ok('throwing listener does not stop dispatch', after === 1);

/* 3. a real DOM node still goes to the binding */
const node = Object.create(protos.Element);
nativeCalls.length = 0;
node.addEventListener('click', () => {});
node.dispatchEvent({ type: 'click' });
node.removeEventListener('click', () => {});
ok('DOM node still hits the native methods',
   nativeCalls.join(',') === 'add,dispatch,remove');

/* 4. dispatchEvent return value follows defaultPrevented */
ok('dispatchEvent returns true by default', t.dispatchEvent({ type: 'none' }) === true);
ok('dispatchEvent returns false when prevented',
   t.dispatchEvent({ type: 'none', defaultPrevented: true }) === false);

console.log(fails ? '\n' + fails + ' FAILED' : '\nall passed');
process.exit(fails ? 1 : 0);
