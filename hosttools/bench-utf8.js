/* Rough cost of the JS UTF-8 loops against a C-speed codec, so the size of
 * the win the binding buys is on the record. Host figures; the guest is an
 * order of magnitude slower but the RATIO is the interesting part. */
const fs = require('fs'), vm = require('vm'), path = require('path');
const src = fs.readFileSync(path.join(__dirname,
  '../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/polyfill.js'), 'utf8');

function sandbox(withBindings) {
  const s = {};
  s.window = s; s.self = s; s.console = console;
  s.setTimeout = setTimeout; s.clearTimeout = clearTimeout;
  s.setInterval = setInterval; s.clearInterval = clearInterval;
  s.Promise = Promise;
  s.btoa = (x) => Buffer.from(x, 'latin1').toString('base64');
  s.atob = (x) => Buffer.from(x, 'base64').toString('latin1');
  const C = () => class { };
  for (const n of ['DOMTokenList','DOMSettableTokenList','Node','Element',
                   'HTMLElement','Document','CharacterData','DocumentFragment',
                   'Event','MouseEvent','EventTarget']) { s[n] = C(); }
  s.navigator = { userAgent: 't', language: 'en' };
  s.location = { href: 'http://e/', protocol: 'http:', host: 'e' };
  s.document = null;
  s.addEventListener = () => {}; s.removeEventListener = () => {};
  s.getComputedStyle = () => ({});
  if (withBindings) {
    const enc = new TextEncoder(), dec = new TextDecoder('utf-8', {ignoreBOM:true});
    s.__nsUtf8Encode = (x) => enc.encode(String(x));
    s.__nsUtf8Decode = (b) => (b && b.buffer !== undefined) || b instanceof ArrayBuffer
        ? dec.decode(b) : null;
  }
  vm.createContext(s);
  vm.runInContext(src, s, { filename: 'polyfill.js' });
  return s;
}

const text = ('Ω≈ç√ the quick brown fox jumps over the lazy dog 0123456789 ' +
              'привет мир 漢字テスト ').repeat(400);          /* ~40 KB */
const bytes = new TextEncoder().encode(text);
const N = 40;

function time(fn) {
  fn(); /* warm */
  const t = process.hrtime.bigint();
  for (let i = 0; i < N; i++) { fn(); }
  return Number(process.hrtime.bigint() - t) / 1e6 / N;
}

for (const withB of [false, true]) {
  const w = sandbox(withB);
  const d = new w.TextDecoder(), e = new w.TextEncoder();
  const td = time(() => d.decode(bytes));
  const te = time(() => e.encode(text));
  console.log(`${withB ? 'binding' : 'JS loop'}: decode ${td.toFixed(2)} ms  ` +
              `encode ${te.toFixed(2)} ms   (${bytes.length} bytes x${N})`);
}
