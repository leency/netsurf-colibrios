/* ---- Promise ---------------------------------------------------- */
(function (global, nsk) {
  "use strict";

  /* A Promise that is missing `finally`.
   *
   * The engine's intrinsic has it, so a Promise without it is one the PAGE
   * installed: a "modern" core-js build replaces the constructor when its
   * feature detection dislikes ours, and that build omits the
   * es.promise.finally module because its target browsers all ship it.
   * seznam.cz dies on exactly that -- redux-saga throws "Promise.finally is
   * not a function" out of task.toPromise().catch(...).finally(...) and takes
   * the whole hydration with it. Worse, the site picked the modern bundle in
   * the first place BECAUSE the intrinsic's finally answered its
   * feature-detect, before core-js swapped the constructor out.
   *
   * So one pass at polyfill time is not enough: the replacement happens
   * later, while the page's own scripts run. Re-check at DOMContentLoaded,
   * which is delivered to listeners in registration order -- this file runs
   * before any page script, so this listener runs before the page's, and
   * before anything the page schedules from it.
   *
   * Defined non-enumerably, like the real one, so `for (k in promise)` does
   * not start reporting it. */
  function ensurePromiseFinally() {
    var C = global.Promise, proto;

    if (typeof C !== 'function') {
      return;
    }
    proto = C.prototype;
    if (!proto || typeof proto['finally'] === 'function') {
      return;
    }

    function fin(cb) {
      var Ctor = (this && this.constructor) || global.Promise;
      var run = typeof cb === 'function' ? cb : function () { };

      return this.then(
        function (v) {
          return Ctor.resolve(run()).then(function () { return v; });
        },
        function (e) {
          return Ctor.resolve(run()).then(function () { throw e; });
        });
    }

    try {
      Object.defineProperty(proto, 'finally', {
        value: fin, writable: true, configurable: true,
        enumerable: false
      });
    } catch (e) {
      try { proto['finally'] = fin; } catch (e2) { }
    }
  }

  ensurePromiseFinally();
  try {
    document.addEventListener('DOMContentLoaded', ensurePromiseFinally);
    global.addEventListener('DOMContentLoaded', ensurePromiseFinally);
    global.addEventListener('load', ensurePromiseFinally);
  } catch (e) { }
})
