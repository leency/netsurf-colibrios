/*
 * F4 probe #36: rozetka.com.ua -- what is the third initializer awaiting?
 *
 * #35 pinned the group beyond doubt:
 *
 *   ALLDIAG #1 n=3 stuck=[2] states=ok,ok,pending
 *   ALLDIAG #1 called-from ... at runInitializers
 *              (chunk-NSDX4FJZ.js:6:111021) ...
 *
 * That is Angular's ApplicationInitStatus. Three APP_INITIALIZERs, two done,
 * the third parked, so donePromise never resolves and the root component is
 * never created.
 *
 * Member [2] stayed `(untracked)` even with .then() tagging, and that is not
 * a gap in the instrument -- it is the finding. A promise that passes through
 * neither the constructor nor .then() is one the engine made directly, which
 * for an initializer means an ASYNC FUNCTION. An async function that never
 * settles is suspended at an await, so the question is no longer where its
 * promise came from but what it is waiting on.
 *
 * This build therefore watches the things it could be waiting on and reports
 * any that are handed out and never honoured (CBDIAG lines): animation
 * frames, idle callbacks, microtasks, short timers, and the one-shot
 * document/window events whose whole failure mode is being subscribed to
 * after they already fired.
 *
 * This probe adds the direct liveness checks for the same schedulers, so
 * their state is on the record whether or not the app happened to use them.
 */
(function () {
  var L = function () {
    var a = [];
    for (var i = 0; i < arguments.length; i++) a.push(arguments[i]);
    console.log('PROBE36 ' + a.join(' '));
  };

  function safe(fn) {
    try { return fn(); } catch (e) { return '<threw ' + e + '>'; }
  }

  L('==== state ====');
  var root = document.querySelector('rz-app-root');
  L('  rz-app-root __ngContext__ =',
    root ? safe(function () { return typeof root.__ngContext__; }) : 'MISSING');
  var mc = document.querySelector('rz-main-page-content');
  L('  main-page-content children =', mc ? mc.children.length : 'MISSING');
  L('  document.readyState =', document.readyState);

  L('==== scheduler liveness ====');
  var pending = {};

  function check(name, arm) {
    pending[name] = true;
    safe(function () {
      arm(function () {
        pending[name] = false;
        L('  ' + name, 'FIRED');
      });
      return 1;
    });
  }

  check('setTimeout(0)', function (done) { setTimeout(done, 0); });
  check('setTimeout(100)', function (done) { setTimeout(done, 100); });
  check('requestAnimationFrame', function (done) {
    requestAnimationFrame(done);
  });
  check('requestIdleCallback', function (done) { requestIdleCallback(done); });
  check('queueMicrotask', function (done) { queueMicrotask(done); });
  check('Promise.then', function (done) { Promise.resolve().then(done); });
  check('async/await', function (done) {
    (async function () { await null; done(); }());
  });
  check('MessageChannel/postMessage', function (done) {
    var fired = false;
    window.addEventListener('message', function h(e) {
      if (fired) return;
      fired = true;
      done();
    });
    window.postMessage('probe36', '*');
  });

  L('==== awaited-value shapes ====');
  L('  document.fonts =', safe(function () { return typeof document.fonts; }));
  L('  document.fonts.ready =', safe(function () {
    return document.fonts && typeof document.fonts.ready;
  }));
  L('  navigator.serviceWorker =',
    safe(function () { return typeof navigator.serviceWorker; }));
  L('  customElements.whenDefined =',
    safe(function () { return typeof customElements.whenDefined; }));
  L('  rz-app-root defined? =', safe(function () {
    return typeof customElements.get('rz-app-root');
  }));

  setTimeout(function () {
    var dead = [];
    for (var k in pending) if (pending[k]) dead.push(k);
    L('==== +4s ====');
    L('  NEVER FIRED:', dead.length ? dead.join(', ') : '(none - all alive)');
    L('==== done ====');
  }, 4000);
})();
