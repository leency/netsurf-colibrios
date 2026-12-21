/* The platform layer this browser writes in JavaScript.
 *
 * Run in every document's realm before generics.js. This file holds the
 * helpers the sections share and runs the sections, polyfill/<name>.js, in
 * the order of the section() calls below; each one installs a feature.
 */

/* ------------------------------------------------------------------ *
 * ColibriOS additions.
 *
 * The engine (QuickJS) brings the language; what is missing is the browser
 * globals that ordinary page scripts assume exist. A missing global is
 * fatal -- the ReferenceError aborts the whole script -- so providing even
 * a stub is usually the difference between a page working and doing
 * nothing at all.
 * ------------------------------------------------------------------ */

/* Last-ditch guard: an exception escaping this file aborts creation of
 * the page's JS thread entirely (and NetSurf retries per script, so a
 * fatal polyfill costs 100% CPU on script-heavy pages). Nothing in here
 * is worth that. */
try {
(function (global) {
  "use strict";

  /* Install a global. Plain assignment is a trap here: the generated
   * Window bindings expose several names as PROTOTYPE accessors with a
   * getter but no setter (localStorage, sessionStorage) or as
   * non-writable methods (requestAnimationFrame) -- in strict mode an
   * assignment then THROWS, and an error escaping this file aborts JS
   * thread creation for the whole page (every script retries, pegging
   * the CPU; seen on notebookcheck.com). defineProperty creates an own
   * property on the window object itself, which legally shadows any
   * inherited accessor. */
  function def(name, value) {
    markNative(value);
    /* An interface object's `name` is its interface name, and pages read it
     * rather than the identifier. Telegram Web K captures a worker's URL by
     * swapping the constructor for a Proxy under its own name:
     *
     *     [Worker, SharedWorker].forEach(C => window[C.name] = new Proxy(C, t))
     *
     * Our implementation function is `WorkerImpl`, so that shadowed
     * `window.WorkerImpl`, the real constructor ran instead of the trap, and
     * the URL it was there to collect came back undefined -- which then
     * reached `new Worker(undefined)` and threw. The implementations are
     * named for what they are; the published name is fixed here instead of
     * renaming a hundred functions.
     *
     * First def() wins, because the aliases come after the canonical name
     * (IDBCursorWithValue, DOMPointReadOnly, WebKitCSSMatrix all share their
     * primary's implementation) and must not rename it. */
    if (typeof value === 'function' &&
        !Object.prototype.hasOwnProperty.call(value, '\x01\x01NSK_defName')) {
      try {
        Object.defineProperty(value, '\x01\x01NSK_defName',
                              { value: name, configurable: true });
        if (value.name !== name) {
          Object.defineProperty(value, 'name',
                                { value: name, configurable: true });
        }
      } catch (e) { }
    }
    try {
      Object.defineProperty(global, name, {
        value: value,
        writable: true,
        configurable: true
      });
    } catch (e) {
      try { global[name] = value; } catch (e2) { }
    }
  }

  /* def(), for a property of some other object -- a native prototype, as a
   * rule. Plain assignment has the same trap there and worse consequences:
   * nsgenbind used to define every DOM method non-writable, so wrapping one
   * threw in strict mode and killed every polyfill below it. The generator is
   * fixed, but this file must survive a browser build where it is not. */
  function defOn(obj, name, value) {
    defOnError = null;
    markNative(value);
    try {
      Object.defineProperty(obj, name, {
        value: value,
        writable: true,
        configurable: true
      });
      return true;
    } catch (e) {
      defOnError = e;
      try {
        obj[name] = value;
        return obj[name] === value;
      } catch (e2) {
        return false;
      }
    }
  }

  /* Whatever defineProperty last threw. "Read-only" is a conclusion, not an
   * observation, and the two ways to reach it -- a non-configurable property
   * or a non-extensible target -- need different fixes in different files. */
  var defOnError = null;

  /* ---- what this file installs IS the implementation ---------------- *
   *
   * Everything below is this browser's implementation of a standard API. It
   * happens to be written in JavaScript rather than C, which is an internal
   * detail -- engines self-host plenty and still report their builtins as
   * native. But `Function.prototype.toString` tells the truth about where a
   * function came from, so ours read back as source, and code that checks
   *
   *     /\[native code\]/.test(Function.prototype.toString.call(fetch))
   *
   * concludes the environment has been tampered with. That is not a
   * hypothetical: html-load's anti-adblock loader runs exactly that test over
   * a list of APIs it calls "vital", and on notebookcheck.com it found
   * fetch, MutationObserver, IntersectionObserver and requestAnimationFrame
   * all "wrapped", reported "Vital API blocked", and blanked the page.
   *
   * So: mark what def()/defOn() install, and have toString answer for a
   * marked function the way the engine answers for its own. The override is
   * marked too -- an unmarked Function.prototype.toString would be the one
   * loose thread the whole check could be pulled back through.
   *
   * This only ever makes an implementation look like an implementation. A
   * page's own monkey-patch is not marked and still reads back as source.
   */
  var nsNativeSet = (typeof global.WeakSet === 'function') ?
      new global.WeakSet() : null;
  var NS_NATIVE_MARK = '__nsNative';

  function markNative(fn) {
    if (typeof fn !== 'function') {
      return fn;
    }
    try {
      if (nsNativeSet) {
        nsNativeSet.add(fn);
      } else {
        Object.defineProperty(fn, NS_NATIVE_MARK, {
          value: true,
          enumerable: false,
          writable: false,
          configurable: true
        });
      }
    } catch (e) { }
    return fn;
  }

  /* Where an accessor for `obj`'s interface belongs: its prototype, which is
   * what a browser has (an own property of navigator or document shows in
   * Object.getOwnPropertyNames, which is empty in Firefox and Chromium and
   * which BotGuard on youtube.com reads). Never Object.prototype: that is
   * every object's prototype, and a getter there answers for all of them,
   * turning an ordinary `obj.locks = 1` anywhere on the page into a throw.
   * A host that hands us a bare object for navigator (tools/polyfilltest.mjs)
   * gets the accessor on the object itself instead. */
  function nsHostProto(obj) {
    var proto = null;

    if (obj === null || obj === undefined) {
      return obj;
    }
    try {
      proto = Object.getPrototypeOf(obj);
    } catch (e) { }
    return (!proto || proto === Object.prototype) ? obj : proto;
  }

  function isMarkedNative(fn) {
    try {
      return nsNativeSet ? nsNativeSet.has(fn) :
          (fn && fn[NS_NATIVE_MARK] === true);
    } catch (e) {
      return false;
    }
  }

  (function () {
    var orig = Function.prototype.toString;

    if (typeof orig !== 'function') {
      return;
    }

    var shim = function toString() {
      if (isMarkedNative(this)) {
        /* SpiderMonkey's spelling (we claim Firefox), which is also what
         * the engine gives its own builtins -- a one-line V8 form here
         * made fetch and Math.cos read back differently. */
        return 'function ' + (this.name || '') + '() {\n    [native code]\n}';
      }
      return orig.apply(this, arguments);
    };

    markNative(shim);

    try {
      Object.defineProperty(Function.prototype, 'toString', {
        value: shim,
        writable: true,
        configurable: true
      });
    } catch (e) { }
  }());

  /* Make `Object.prototype.toString.call(new Ctor())` say "[object Tag]".
   * A shimmed class is a plain constructor, so it answers "[object Object]"
   * to the one question libraries actually ask about an unfamiliar value --
   * axios and friends branch on exactly this to decide whether a body is
   * binary or something to JSON.stringify. Silent when the engine has no
   * symbols; the caller's shim still works, it is just less recognisable. */
  function nsTagAs(ctor, tag) {
    if (typeof ctor !== 'function' || !ctor.prototype ||
        typeof global.Symbol !== 'function' || !global.Symbol.toStringTag) {
      return;
    }
    try {
      Object.defineProperty(ctor.prototype, global.Symbol.toStringTag, {
        value: tag,
        writable: false,
        configurable: true
      });
    } catch (e) { }
  }

  /* Why defOn() could not install `name` on `obj`, in the terms the binding
   * generator uses: own vs inherited, the three attribute bits, and whether
   * the target would accept a new property at all. */
  function whyUnwritable(obj, name) {
    var d = null, ext = '?', own = '?';

    try {
      own = Object.prototype.hasOwnProperty.call(obj, name) ?
          'own' : 'inherited';
    } catch (e) { }
    try { d = Object.getOwnPropertyDescriptor(obj, name) || null; } catch (e) { }
    try { ext = String(Object.isExtensible(obj)); } catch (e) { }

    return own +
      (d ? ' writable=' + d.writable +
           ' enumerable=' + d.enumerable +
           ' configurable=' + d.configurable +
           (d.get || d.set ? ' accessor' : '')
         : ' no-descriptor') +
      ' extensible=' + ext +
      (defOnError ? ' threw=' + describe(defOnError) : '');
  }

  /* console.warn, if there is one, and never throwing if there is not. */
  function warn(msg) {
    try {
      if (typeof global.console === 'object' && global.console !== null &&
          typeof global.console.warn === 'function') {
        global.console.warn(msg);
      }
    } catch (e2) { }
  }

  /* Describe a thrown value WITHOUT converting it implicitly.
   *
   * 'failed: ' + e runs ToString on e in a native frame, so a value with no
   * callable toString -- a null-prototype object, or a binding whose accessor
   * throws -- makes the report itself throw, replacing the error it was meant
   * to name. Read the fields one at a time and guard every one. */
  function describe(e) {
    var s = '';

    if (e === null || (typeof e !== 'object' && typeof e !== 'function')) {
      try {
        return String(e);
      } catch (e2) {
        return '[' + (typeof e) + ']';
      }
    }
    try { if (typeof e.name === 'string') s = e.name; } catch (e2) { }
    try {
      if (typeof e.message === 'string') {
        s = s ? s + ': ' + e.message : e.message;
      }
    } catch (e2) { }
    try {
      if (typeof e.stack === 'string' && e.stack !== '') {
        s = s + '\n' + e.stack;
      }
    } catch (e2) { }
    return s !== '' ? s : '[' + (typeof e) + ' with no readable message]';
  }

  /* An exception escaping a handler must not take the caller down with it --
   * these are all called from a timer or a fetch callback, where there is no
   * page code left on the stack to catch anything. */
  function reportError(e) {
    try {
      if (global.console && global.console.error) {
        global.console.error(describe(e));
      }
    } catch (e2) { }
  }

  /* Run one independent polyfill section. The file's outermost try/catch keeps
   * a failure from aborting thread creation, but it also means the first throw
   * costs every section after it -- which is how a read-only XHR method took
   * fetch down with it. Sections that patch native objects go through here.
   *
   * The sections live in polyfill/<name>.js and are run by name. The C side
   * compiles each file to a function (global, nsk) and hands them over under
   * a hidden key. nsk carries the helpers of this file (nskHelpers()) and
   * whatever earlier files returned for later ones (`return { x: x }`). An
   * inline section is numbered in file order so the log names which one
   * died. nsShared is where sections leave values for each other. */
  var sectionCount = 0;
  var sectionFiles = global['\x01\x01NSK_sections'] || {};
  var sectionExports = {};
  var nsShared = {};

  function section(fn) {
    var name = '#' + (++sectionCount);
    var nsk, out, k;

    try {
      if (typeof fn === 'string') {
        name = fn;
        fn = sectionFiles[name];
        if (typeof fn !== 'function') {
          warn('polyfill section ' + name + ' missing');
          return;
        }
        nsk = nskHelpers();
        for (k in sectionExports) {
          nsk[k] = sectionExports[k];
        }
        out = fn(global, nsk);
        if (out) {
          for (k in out) {
            sectionExports[k] = out[k];
          }
        }
      } else {
        fn();
      }
    } catch (e) {
      warn('polyfill section ' + name + ' failed: ' + describe(e));
    }
  }

  /* What polyfill/*.js may use of this file; a file takes what it needs at
   * its top. Built per call, so a file reads each value as a closure here
   * would have at that moment. */
  function nskHelpers() {
    return {
      def: def,
      defOn: defOn,
      describe: describe,
      markNative: markNative,
      needsCtor: needsCtor,
      nsClearTimeout: nsClearTimeout,
      nsHostProto: nsHostProto,
      nsMicrotask: nsMicrotask,
      nsSetTimeout: nsSetTimeout,
      nsShared: nsShared,
      nsTagAs: nsTagAs,
      reportError: reportError,
      section: section,
      tick: tick,
      warn: warn,
      whyUnwritable: whyUnwritable,
      withCallback: withCallback
    };
  }

  /* Does `name` need providing? Presence is not the question.
   *
   * nsgenbind publishes every interface named in the IDL, implemented or
   * not: the unimplemented ones get a constructor that throws "Bad
   * constructor". So `if (!global.X)` sees a function, concludes the
   * feature works, and skips the polyfill -- leaving the throwing stub in
   * place for page scripts to fall into. MutationObserver was exactly
   * this, and it killed imgur's bundle at `new MutationObserver(cb)`.
   *
   * `probe` constructs the real thing with valid arguments; a genuine
   * implementation must survive it, and a stub cannot. Pass one whenever
   * the constructor has required arguments -- `new MutationObserver()`
   * with no callback throws in a real browser too, and without the probe
   * we would replace a working implementation with our stub.
   */
  function needsCtor(name, probe) {
    var C = global[name];

    if (typeof C !== 'function') {
      return true;
    }
    try {
      if (probe) {
        probe(C);
      } else {
        new C();
      }
      return false;
    } catch (e) {
      return true;
    }
  }

  function withCallback(C) { return new C(function () { }); }

  /* First: what used to run as script-level code ahead of all this. */
  section('domtokenlist');

  section('console');

  /* ---- native timer capture --------------------------------------- *
   * Everything in this file that needs a macrotask must go through the
   * ENGINE's setTimeout, not whatever `global.setTimeout` resolves to at
   * call time. Frameworks replace the global one: meta.com swaps in a
   * wrapper routed through its JSScheduler, whose own pump waits on our
   * MessageChannel -- whose delivery then resolved global.setTimeout to
   * that very wrapper. Deadlock, no errors, page frozen. A real browser
   * is immune because its MessageChannel does not ride on setTimeout.
   * Capture the binding now, before any page script has run. */
  var nativeSetTimeout = typeof global.setTimeout === 'function' ?
      global.setTimeout : null;
  var nativeClearTimeout = typeof global.clearTimeout === 'function' ?
      global.clearTimeout : null;
  function nsSetTimeout(fn, ms) {
    if (nativeSetTimeout === null) {
      nativeSetTimeout = global.setTimeout;
    }
    return nativeSetTimeout.call(global, fn, ms);
  }
  function nsClearTimeout(handle) {
    if (nativeClearTimeout === null) {
      nativeClearTimeout = global.clearTimeout;
    }
    return nativeClearTimeout.call(global, handle);
  }

  /* ---- native microtask capture ---------------------------------- *
   * The same lesson one paragraph up, for microtasks, and the round
   * trip is worse: `global.Promise` is not ours to read later.
   * core-js REPLACES it -- it rejects the engine's Promise on any
   * page with no PromiseRejectionEvent, which is every page here --
   * and then schedules its own reactions on a MutationObserver over
   * a detached text node. Delivery of MutationObserver records is
   * this very microtask. Read the global at call time and the two
   * wait for each other for ever: on web.mit.edu not one promise
   * reaction ran all page (JS_EnqueueJob was never called at all),
   * Vue never re-rendered after mount, and its search box painted
   * the placeholder attribute of the first render under the site's
   * own overlay span -- the same words twice, in two sizes.
   *
   * Capture the engine's Promise and its `then` now, before any page
   * script can swap either, and fall back to a task if the engine
   * has none. */
  var nativePromise = (typeof global.Promise === 'function') ?
      global.Promise : null;
  var nativePromiseThen = (nativePromise !== null &&
      typeof nativePromise.prototype.then === 'function') ?
      nativePromise.prototype.then : null;
  var nativeResolved = null;

  function nsMicrotask(fn) {
    if (nativePromiseThen !== null) {
      try {
        if (nativeResolved === null) {
          nativeResolved = nativePromise.resolve();
        }
        nativePromiseThen.call(nativeResolved, fn);
        return;
      } catch (e) {
        /* fall through to the task queue */
      }
    }
    nsSetTimeout(fn, 0);
  }

  /* ---- microtask queue ------------------------------------------- */
  /* setTimeout is the only scheduling primitive we have, and Window's
   * binding clamps the delay to 10ms.  Promise callbacks are therefore
   * slower than real microtasks, but ordering between them is correct. */
  var mqueue = [];
  var mscheduled = false;

  function drain() {
    var q = mqueue;
    mscheduled = false;
    mqueue = [];
    for (var i = 0; i < q.length; i++) {
      try { q[i](); } catch (e) { }
    }
  }

  function tick(fn) {
    mqueue.push(fn);
    if (!mscheduled) {
      mscheduled = true;
      nsSetTimeout(drain, 0);
    }
  }

  section('promise');

  section('animation-frame');

  /* ---- window.postMessage ------------------------------------------ *
   * Deliberately NOT polyfilled any more.
   *
   * There used to be a self-delivery shim here, written when the Window
   * binding's postMessage was a stub that swallowed the message. It was
   * installed with def(), i.e. as an OWN property of the global, so once the
   * real implementation arrived the shim went on shadowing it -- and being
   * indistinguishable from it, since both return undefined. What gave it away
   * was tests/postmsg.html: every cross-frame leg passed while the two
   * self-post assertions never printed at all, because the shim's synthetic
   * Event could not carry a `data` property.
   *
   * Routing now lives in desktop/post_message.c and covers self-posts, frames
   * and window.parent alike. */

  section('selection');

  section('editing');

  section('web-storage');

  section('svg-element');

  section('svg-geometry');

  section('svg-rect');

  section('svg-viewbox');

  section('svg-focus');

  section('svg-animated-string');

  section('match-media');

  section('mutation-observer');

  section('geometry-batch');

  section('resize-observer');

  /* PerformanceObserver lives with the performance timeline it observes;
   * see the "performance" section further down. */

  section('service-worker');

  section('gamepads');

  section('audio-context');

  section('webgl');

  section('image-ctor');

  section('audio-ctor');

  section('vttcue');

  section('idl-constants');

  section('xhr-event-target');

  section('bbc-video');

  section('youtube-video');

  section('path2d');

  section('indexeddb');

  section('intersection-observer');

  section('newrelic');

  section('url');

  section('event-classes');

  section('cookie-change-event');

  section('font-face');

  section('create-image-bitmap');

  section('offscreen-canvas');

  section('messaging');


  section('text-encoding');

  section('performance');

  section('dom-exception');

  section('page-visibility');

  section('navigator');

  section('web-locks');

  section('crypto-digest');

  section('crypto-subtle');

  section('idle-callback');

  section('visual-viewport');

  section('blob');

  section('media-source');

  section('canvas-toblob');

  section('image-decode');

  section('file-list');

  section('file-reader');

  section('validity-state');

  section('select-index');

  section('form-data');

  section('xhr-body');

  section('abort');

  section('fetch');

  section('cache-storage');

  section('event-source');

  section('streams');

  section('text-encoding-streams');

  section('compression-streams');

  section('dom-conveniences');

  section('web-animations');

  section('parentnode-append');

  section('cssstylesheet');

  section('shadowroot-global');

  section('attach-shadow');

  section('active-element');

  section('intl');

  section('number-locale');

  section('clipboard');

  section('idl-helpers');

  section('geolocation');

  section('user-activation');

  section('permissions');

  section('css-supports-parser');

  section('css-supports');

  section('google-dumpexception');
  section('csp-violation-event');

  section('input-event');

  section('speech-event');

  section('uievent-init');

  section('svg-dom');

  section('traversal-range');

  section('xpath');

  /* ---- CSSStyleDeclaration named properties ----------------------------
   *
   * CSSOM gives every supported property an IDL attribute on
   * CSSStyleDeclaration, in camelCase, so `el.style.backgroundColor` is the
   * declaration for `background-color`. Which properties those are is the
   * CSS parser's business and changes with it, so the binding publishes the
   * parser's own list on the prototype (CSSStyleDeclaration.bnd) and the
   * accessors are built from it here rather than hand-listed in the IDL.
   *
   * This is not decoration. Feature detection universally asks
   * "is 'gridTemplateColumns' in element.style" and then assigns to find out
   * whether a value is understood; a prototype carrying sixty of two hundred
   * properties answers no to two thirds of the web's capability questions,
   * whatever the engine can actually do.
   */
  /* ---- CSSOM View odds and ends --------------------------------------
   *
   * Small APIs that pages reach for constantly and that this port had the
   * parts for but never exposed.
   */
  section('domrect');

  section('dommatrix');

  section('structured-clone');

  section('scrolling-element');

  section('style-declaration');

  /* Last: the Firefox shape only parks a function for the C side, which
   * runs it once generics.js has been through (nsq_run_shape). */
  section('cssom-rules');

  section('firefox-shape');
}(this));
} catch (e) { }


