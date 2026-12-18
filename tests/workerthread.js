/* The worker half of workerthread.html. On a thread of its own this is a
 * separate QuickJS runtime (nsk_worker_boot.js is its global scope); on the
 * old same-thread path it would run inside the page and freeze it while it
 * spins -- which is exactly what the page measures. */

function check(ok, what) {
  postMessage({ t: 'check', ok: !!ok, what: what });
}

onmessage = function (e) {
  var d = e.data;

  if (d.cmd === 'spin') {
    /* Burn CPU without once returning to the event loop. */
    var t0 = performance.now(), n = 0;

    while (performance.now() - t0 < d.ms) {
      n++;
    }
    postMessage({ t: 'spun', ms: Math.round(performance.now() - t0), n: n });
  } else if (d.cmd === 'port') {
    /* reCAPTCHA's shape: a port arrives, every request after that goes
     * over it, and each request carries a fresh port for its answer. */
    var p = e.ports[0];

    p.onmessage = function (ev) {
      ev.ports[0].postMessage({ answer: ev.data.q * 2 });
    };
    p.postMessage({ ready: true });
  } else if (d.cmd === 'fetch') {
    fetch(d.url).then(function (r) { return r.text(); }).then(function (t) {
      postMessage({ t: 'fetched', len: t.length, head: t.slice(0, 15) });
    }, function (err) {
      postMessage({ t: 'fetched', err: String(err) });
    });
  } else if (d.cmd === 'bytes') {
    postMessage({ t: 'bytes', sum: d.buf.reduce(function (a, b) { return a + b; }, 0),
                  back: new Uint8Array(d.buf).reverse() });
  }
};

check(typeof document === 'undefined', 'no document in the worker');
check(self instanceof WorkerGlobalScope, 'self instanceof WorkerGlobalScope');
check(new TextDecoder().decode(new TextEncoder().encode('€')) === '€',
      'TextEncoder/TextDecoder');
check(new URL('b', 'https://x.test/a/c').href === 'https://x.test/a/b', 'URL');
/* WorkerNavigator exists only in the thread's scope. */
postMessage({ t: 'hello', where: typeof WorkerNavigator === 'function' ?
              'own thread' : 'page thread' });
