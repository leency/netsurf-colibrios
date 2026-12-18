function ok(c, m) { postMessage({ t: 'check', ok: !!c, m: m }); }

self.onmessage = function (e) {
  var d = e.data;
  if (d.cmd === 'echo') {
    postMessage({ t: 'echo', v: d.v });
  } else if (d.cmd === 'port') {
    var p = e.ports[0];
    p.onmessage = function (ev) { p.postMessage({ pong: ev.data.ping * 2 }); };
  } else if (d.cmd === 'mkchan') {
    var ch = new MessageChannel();
    ch.port1.onmessage = function (ev) {
      postMessage({ t: 'viaWorkerPort', v: ev.data, n: ev.ports.length });
      if (ev.ports.length) {
        ev.ports[0].postMessage({ reply: 'on the fresh port' });
      }
    };
    postMessage({ t: 'chan' }, [ch.port2]);
  } else if (d.cmd === 'fetch') {
    fetch('https://example.test/x?y=1').then(function (r) {
      return r.text().then(function (t) {
        postMessage({ t: 'fetched', v: t, status: r.status,
                      ct: r.headers.get('Content-Type') });
      });
    }, function (err) { postMessage({ t: 'fetched', err: String(err) }); });
  } else if (d.cmd === 'xhr') {
    var x = new XMLHttpRequest();
    x.open('GET', '/sync.txt', false);
    x.send();
    postMessage({ t: 'xhr', status: x.status, text: x.responseText });
  } else if (d.cmd === 'import') {
    try {
      importScripts('https://example.test/lib.js');
      postMessage({ t: 'imported', v: self.LIBVAL });
    } catch (err) {
      postMessage({ t: 'imported', err: String(err) });
    }
  } else if (d.cmd === 'throw') {
    throw new Error('boom from worker');
  } else if (d.cmd === 'close') {
    close();
  }
};

ok(typeof self === 'object' && self === globalThis, 'self is the global');
ok(self instanceof WorkerGlobalScope, 'self instanceof WorkerGlobalScope');
ok(typeof document === 'undefined' && typeof window === 'undefined',
   'no document/window');
ok(location.href === 'https://www.google.com/recaptcha/api2/webworker.js?hl=en' &&
   location.origin === 'https://www.google.com' && location.search === '?hl=en',
   'location ' + location.href);
ok(navigator.userAgent === 'UA' && navigator.languages[0] === 'en-US',
   'navigator');
ok(self.origin === 'https://www.google.com', 'origin');
var s = 'héllo €😀';
ok(new TextDecoder().decode(new TextEncoder().encode(s)) === s,
   'text round trip');
ok(new TextEncoder().encode(s).length === 14,
   'utf-8 length ' + new TextEncoder().encode(s).length);
var td = new TextDecoder(), enc = new TextEncoder().encode(s);
var part = td.decode(enc.subarray(0, 12), { stream: true }) +
  td.decode(enc.subarray(12));
ok(part === s, 'streaming decode ' + JSON.stringify(part));
var fatalThrew = false;
try {
  new TextDecoder('utf-8', { fatal: true }).decode(new Uint8Array([0xff]));
} catch (e) { fatalThrew = e instanceof TypeError; }
ok(fatalThrew, 'fatal decode throws');
function href(a, b) {
  try { return new URL(a, b).href; } catch (e) { return 'THROW ' + e; }
}
ok(href('../a/b?c=d#e', 'https://x.org/p/q/r') === 'https://x.org/p/a/b?c=d#e',
   'url relative ' + href('../a/b?c=d#e', 'https://x.org/p/q/r'));
ok(href('HTTPS://X.ORG:443/./a/../b') === 'https://x.org/b',
   'url normalise ' + href('HTTPS://X.ORG:443/./a/../b'));
ok(href('//cdn.y/z', 'https://x.org/') === 'https://cdn.y/z',
   'url scheme-relative ' + href('//cdn.y/z', 'https://x.org/'));
ok(href('?q', 'https://x.org/a/b?old#h') === 'https://x.org/a/b?q',
   'url query-only ' + href('?q', 'https://x.org/a/b?old#h'));
ok(href('#f', 'https://x.org/a?b') === 'https://x.org/a?b#f', 'url hash-only');
ok(href('data:text/plain,hi') === 'data:text/plain,hi', 'url data');
ok(href('http://a b').indexOf('THROW') === 0, 'url bad host throws');
ok(href('https://u:p@h.x:8080/p a') === 'https://u:p@h.x:8080/p%20a',
   'url creds/port/encode ' + href('https://u:p@h.x:8080/p a'));
var u = new URL('https://a.b/c?x=1&y=2');
u.searchParams.append('z', 'a b');
ok(u.href === 'https://a.b/c?x=1&y=2&z=a+b', 'searchParams ' + u.href);
ok(new URLSearchParams('a=1&b=%20x+y').get('b') === ' x y',
   'URLSearchParams decode');
var arr = new Uint8Array(16);
crypto.getRandomValues(arr);
ok(arr.some(function (x) { return x !== 0; }), 'getRandomValues');
ok(/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab]/.test(crypto.randomUUID()),
   'randomUUID');
var sc = structuredClone({ a: new Map([[1, 2]]), b: new Uint8Array([1, 2, 3]),
                           d: new Date(5) });
ok(sc.a.get(1) === 2 && sc.b[2] === 3 && sc.d.getTime() === 5,
   'structuredClone');
crypto.subtle.digest('SHA-256', new Uint8Array([1])).then(function (b) {
  ok(b instanceof ArrayBuffer && b.byteLength === 32, 'subtle.digest');
});
ok(typeof self.addEventListener === 'function' &&
   typeof addEventListener === 'function', 'EventTarget on the global');
var evs = 0;
addEventListener('ping', function (e) { evs += e.detail; });
self.dispatchEvent(new CustomEvent('ping', { detail: 2 }));
ok(evs === 2, 'dispatchEvent on self');

var order = [];
setTimeout(function () { order.push('t2'); }, 20);
setTimeout(function () { order.push('t1'); }, 10);
Promise.resolve().then(function () { order.push('micro'); });
var iv = 0;
var ivh = setInterval(function () {
  if (++iv === 3) { clearInterval(ivh); order.push('iv3'); }
}, 5);
var dead = setTimeout(function () { order.push('CLEARED-RAN'); }, 15);
clearTimeout(dead);
setTimeout(function () {
  ok(order[0] === 'micro' && order.indexOf('t1') < order.indexOf('t2') &&
     order.indexOf('iv3') > 0 && order.indexOf('CLEARED-RAN') < 0,
     'timers ' + order.join());
}, 80);

/* A local channel: both ends in the worker. */
var sentLocal = { v: 1 };
var lc = new MessageChannel();
lc.port2.onmessage = function (e) {
  ok(e.data.v === 1 && e.data !== sentLocal, 'local channel clones');
};
lc.port1.postMessage(sentLocal);

postMessage({ t: 'ready', bin: new Uint8Array([9, 8, 7]),
              m: new Map([['k', 'v']]),
              cyc: (function () { var o = {}; o.self = o; return o; })() });
