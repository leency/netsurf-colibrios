/* The page half of unit_worker.js, for workertest.exe. Plays polyfill.js:
 * answers fetches, drives port traffic by key, counts the worker's checks. */
var INIT = { url: 'https://www.google.com/recaptcha/api2/webworker.js?hl=en',
             name: 'w', origin: 'https://www.google.com', secure: true,
             nav: { userAgent: 'UA', languages: ['en-US', 'en'] },
             inlined: [] };
var pass = 0, fail = 0, t0 = now();

function ab(s) {
  var u = new Uint8Array(s.length);
  for (var i = 0; i < s.length; i++) u[i] = s.charCodeAt(i);
  return u.buffer;
}
function check(c, m) { if (c) { pass++; } else { fail++; print('FAIL', m); } }
function next(cmd, ports) {
  post({ t: 'msg', data: { cmd: cmd }, ports: ports || [] });
}

function recv(env, tag) {
  var d;

  switch (env.t) {
  case 'log':
    print('LOG', env.s);
    return;
  case 'err':
    print('ERR', env.message, env.filename + ':' + env.lineno);
    check(/boom from worker/.test(env.message), 'uncaught error reported');
    next('close');
    return;
  case 'fetch':
    if (env.url === 'https://example.test/lib.js') {
      check(tag > 0, 'importScripts is a tagged (sync) request');
      post({ t: 'fetchres', id: env.id, status: 200, statusText: 'OK',
             url: env.url, headers: [], body: ab('self.LIBVAL = 7;') }, tag);
    } else if (env.url === 'https://www.google.com/sync.txt') {
      check(tag > 0, 'sync xhr is tagged');
      post({ t: 'fetchres', id: env.id, status: 201, statusText: 'Created',
             url: env.url, headers: [['a', 'b']], body: ab('sync body') },
           tag);
    } else {
      check(tag === 0 && env.method === 'GET', 'async fetch untagged');
      post({ t: 'fetchres', id: env.id, status: 200, statusText: 'OK',
             url: env.url, headers: [['content-type', 'text/plain']],
             body: ab('fetched body') });
    }
    return;
  case 'port':
    if (env.k === 'm1') {
      check(env.data.pong === 42, 'reply over the page port');
      next('mkchan');
    } else if (env.k === 'm2') {
      check(env.data.reply === 'on the fresh port', 'port sent down a port');
      next('fetch');
    } else {
      print('unexpected port', env.k);
    }
    return;
  case 'closed':
    print('worker closed itself');
    print('RESULT pass=' + pass + ' fail=' + fail + ' ms=' +
          Math.round(now() - t0));
    done();
    return;
  case 'msg':
    d = env.data;
    break;
  default:
    print('unknown envelope', env.t);
    return;
  }

  if (d.t === 'check') { check(d.ok, d.m); return; }
  if (d.t === 'ready') {
    check(d.bin instanceof Uint8Array && d.bin[1] === 8, 'typed array crossed');
    check(d.m instanceof Map && d.m.get('k') === 'v', 'Map crossed');
    check(d.cyc.self === d.cyc, 'cycle crossed');
    next('echo');
    return;
  }
  if (d.t === 'echo') {
    next('port', [{ k: 'm1' }]);
    post({ t: 'port', k: 'm1', data: { ping: 21 }, ports: [] });
    return;
  }
  if (d.t === 'chan') {
    check(env.ports.length === 1 && env.ports[0].k === 'w1',
          'worker shipped a port');
    post({ t: 'port', k: 'w1', data: 'hi', ports: [{ k: 'm2' }] });
    return;
  }
  if (d.t === 'viaWorkerPort') {
    check(d.v === 'hi' && d.n === 1, 'page -> worker port with a port');
    return;
  }
  if (d.t === 'fetched') {
    check(d.v === 'fetched body' && d.status === 200 && d.ct === 'text/plain',
          'fetch ' + JSON.stringify(d));
    next('xhr');
    return;
  }
  if (d.t === 'xhr') {
    check(d.status === 201 && d.text === 'sync body',
          'sync xhr ' + JSON.stringify(d));
    next('import');
    return;
  }
  if (d.t === 'imported') {
    check(d.v === 7, 'importScripts ' + JSON.stringify(d));
    next('throw');
    return;
  }
  print('unexpected', JSON.stringify(d));
}
