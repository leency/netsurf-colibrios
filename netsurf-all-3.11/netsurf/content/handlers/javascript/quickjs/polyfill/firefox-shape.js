/* ---- the Firefox 153 shape, run once at the end ------------------------
 *
 * The sections below make the environment read as Firefox 153 does. They
 * are NOT run here: qjs_exec.c (nsq_run_shape) runs them once the thread
 * is complete, after generics.js (which replaces Event and its family with
 * its own wrappers) and nsq_ce_install() (which builds most interface
 * objects). Running
 * them here as well cost ~45% of every document's start-up and changed
 * nothing a page can see: everything in them is idempotent. The function
 * is kept under a plumbing key, out of any enumeration of the window.
 */
(function (outer) {
/* A method-syntax stand-in for f, which has an own `prototype` no native
 * function has; see the walk at the end of the shape. */
function shapeWrap(f, name, kind) {
  var w, len = f.length;

  /* Strict, so a null or primitive `this` reaches f as it came:
   * Function.prototype.toString.call(null) must still throw about null,
   * not about the window a sloppy wrapper would substitute. */
  if (kind === 'get') {
    w = Object.getOwnPropertyDescriptor(
      { get [name]() { 'use strict'; return f.call(this); } }, name).get;
  } else if (kind === 'set') {
    w = Object.getOwnPropertyDescriptor(
      { set [name](v) { 'use strict'; f.call(this, v); } }, name).set;
  } else {
    w = { [name]() { 'use strict'; return f.apply(this, arguments); } }[name];
  }
  try {
    Object.defineProperty(w, 'length', { value: len, configurable: true });
    if (kind === 'value' && f.name && f.name !== name) {
      Object.defineProperty(w, 'name', { value: f.name,
                                         configurable: true });
    }
  } catch (e) { }
  return w;
}

var shape = function () {
/* ---- the Firefox 153 surface --------------------------------------------
 *
 * The User-Agent says Firefox 153 (utils/useragent.c), and bot checks --
 * Google's BotGuard on google.com/search among them, which sent every search
 * to the /sorry captcha and back -- compare what the environment IS with
 * what it claims. A page-side probe run in the real Firefox 153 on the build
 * host and in this browser (the diff is where this section comes from) found
 * these differences, each a thing no real Firefox shows:
 *
 *  - Object.prototype.toString.call(window) was "[object global]", and
 *    navigator, location, history, screen, localStorage, performance and
 *    crypto all read "[object Object]": the interface prototypes had no
 *    @@toStringTag;
 *  - every window member lived on Window.prototype, so the window's own
 *    property list (a bot-detection staple) was nearly empty and
 *    window.hasOwnProperty('document') was false;
 *  - navigator.plugins was empty and a fresh object on every read (Firefox
 *    lists its PDF viewer five times over and returns the same object);
 *    appVersion carried the whole UA tail instead of "5.0 (X11)"; oscpu,
 *    buildID, pdfViewerEnabled and globalPrivacyControl were missing; the
 *    long-removed content-handler methods were present;
 *  - MouseEvent had no layerX/mozPressure/mozInputSource and Event no
 *    originalTarget -- the Gecko-only members a Firefox check looks for;
 *  - screen.colorDepth was 32 (Firefox always says 24) and screen had no
 *    orientation; console carried Object.prototype's methods as its own;
 *    performance.now() had microsecond digits where Firefox clamps to 1 ms;
 *  - QuickJS-ng extras no Firefox has: SharedArrayBuffer outside a
 *    cross-origin-isolated page, Iterator.prototype.chunks/windows/join/
 *    includes, ArrayBuffer.prototype.*Immutable; and Atomics, which every
 *    Firefox has, was missing.
 *
 * Engine-side halves live in quickjs.c: error messages, error.fileName/
 * lineNumber/columnNumber, native toString, stacks named after the page,
 * the port's plumbing globals hidden from enumeration. This section runs
 * last so that it sees -- and corrects -- what everything above installed.
 * Every function here comes from polyfill.js, and quickjs.c prints those as
 * native code.
 */
try {
(function (global) {
  var OP = Object.prototype;
  var hasOwn = function (o, k) {
    try { return OP.hasOwnProperty.call(o, k); } catch (e) { return false; }
  };
  var TAG = typeof Symbol === 'function' ? Symbol.toStringTag : null;

  /* An accessor whose own name is "get <name>", as a WebIDL attribute
   * getter's is. A computed key in a getter literal is what names it. */
  function namedGetter(name, fn) {
    return Object.getOwnPropertyDescriptor(
      { get [name]() { return fn.call(this); } }, name).get;
  }

  function defGetter(obj, name, fn, force) {
    if (!obj || (!force && hasOwn(obj, name))) {
      return;
    }
    try {
      Object.defineProperty(obj, name, {
        get: namedGetter(name, fn), enumerable: true, configurable: true
      });
    } catch (e) { }
  }

  function defConst(obj, name, value) {
    if (!obj || hasOwn(obj, name)) {
      return;
    }
    try {
      Object.defineProperty(obj, name, {
        value: value, enumerable: true, writable: false, configurable: false
      });
    } catch (e) { }
  }

  function drop(obj, names) {
    var i;

    if (!obj) {
      return;
    }
    for (i = 0; i < names.length; i++) {
      if (hasOwn(obj, names[i])) {
        try { delete obj[names[i]]; } catch (e) { }
      }
    }
  }

  function proto(name) {
    var c = global[name];
    return (typeof c === 'function' && c.prototype) ? c.prototype : null;
  }

  /* 1. @@toStringTag on every interface prototype, as WebIDL gives it.
   * ECMAScript's own constructors are left alone: Error.prototype or
   * Array.prototype tagged would change what the language itself answers. */
  var ES = {
    Object: 1, Function: 1, Array: 1, Number: 1, Boolean: 1, String: 1,
    Symbol: 1, Date: 1, RegExp: 1, Promise: 1, Proxy: 1, Map: 1, Set: 1,
    WeakMap: 1, WeakSet: 1, WeakRef: 1, FinalizationRegistry: 1,
    ArrayBuffer: 1, SharedArrayBuffer: 1, DataView: 1, BigInt: 1,
    Iterator: 1, AsyncIterator: 1, Error: 1, EvalError: 1, RangeError: 1,
    ReferenceError: 1, SyntaxError: 1, TypeError: 1, URIError: 1,
    AggregateError: 1, InternalError: 1, SuppressedError: 1,
    DisposableStack: 1, AsyncDisposableStack: 1, Int8Array: 1,
    Uint8Array: 1, Uint8ClampedArray: 1, Int16Array: 1, Uint16Array: 1,
    Int32Array: 1, Uint32Array: 1, Float16Array: 1, Float32Array: 1,
    Float64Array: 1, BigInt64Array: 1, BigUint64Array: 1
  };
  function tagInterfaces(holder) {
    var names, i, n, c, p;

    try { names = Object.getOwnPropertyNames(holder); } catch (e) { return; }
    for (i = 0; i < names.length; i++) {
      n = names[i];
      if (ES[n] || !/^[A-Z]/.test(n)) {
        continue;
      }
      try { c = holder[n]; } catch (e) { continue; }
      if (typeof c !== 'function' || !(p = c.prototype) ||
          typeof p !== 'object' || hasOwn(p, TAG)) {
        continue;
      }
      try {
        Object.defineProperty(p, TAG,
          { value: n, writable: false, enumerable: false, configurable: true });
      } catch (e) { }
    }
  }
  if (TAG) {
    tagInterfaces(global);
    if (global.Window && global.Window.prototype) {
      tagInterfaces(global.Window.prototype);
    }
    [['console', 'console'], ['Intl', 'Intl'], ['Atomics', 'Atomics']]
      .forEach(function (e) {
        var o = global[e[0]];
        if (o && typeof o === 'object' && !hasOwn(o, TAG)) {
          try {
            Object.defineProperty(o, TAG, { value: e[1], writable: false,
              enumerable: false, configurable: true });
          } catch (x) { }
        }
      });
  }

  /* 1b. QuickJS-ng gives the global object an own @@toStringTag, "global",
   * which shadows Window.prototype's: Object.prototype.toString.call(window)
   * read "[object global]". A browser's window has none of its own. */
  if (TAG && hasOwn(global, TAG)) {
    try { delete global[TAG]; } catch (e) { }
  }

  /* 1c. Document and HTMLDocument were one function here, so one of the
   * two names was always wrong -- document read "[object Document]", and
   * Document.name had to be HTMLDocument's or the other way round. Firefox
   * has HTMLDocument as an empty subclass the document is an instance of.
   * Build that: Document keeps the binding's object and prototype (all the
   * members), HTMLDocument gets a prototype of its own on top, and this
   * window's document is re-parented onto it. */
  (function () {
    var D = global.Document, doc = global.document, HP, H;

    if (typeof D !== 'function' || global.HTMLDocument !== D || !D.prototype ||
        !doc) {
      return;
    }
    /* A second run after something re-published the alias: the
     * layer from the first run is already under the document -- reuse it. */
    HP = Object.getPrototypeOf(doc);
    if (HP !== D.prototype && Object.getPrototypeOf(HP) === D.prototype &&
        hasOwn(HP, 'constructor') && typeof HP.constructor === 'function') {
      try {
        Object.defineProperty(global, 'HTMLDocument',
          { value: HP.constructor, writable: true, configurable: true });
      } catch (e) { }
      return;
    }
    HP = Object.create(D.prototype);
    H = { HTMLDocument: function () {
      throw new TypeError('Illegal constructor.');
    } }.HTMLDocument;
    try {
      Object.defineProperty(HP, 'constructor',
        { value: H, writable: true, configurable: true });
      if (TAG) {
        Object.defineProperty(HP, TAG,
          { value: 'HTMLDocument', configurable: true });
        Object.defineProperty(D.prototype, TAG,
          { value: 'Document', configurable: true });
      }
      Object.defineProperty(H, 'prototype', { value: HP, writable: false });
      Object.setPrototypeOf(H, D);
      Object.defineProperty(global, 'HTMLDocument',
        { value: H, writable: true, configurable: true });
      if (Object.getPrototypeOf(doc) === D.prototype) {
        Object.setPrototypeOf(doc, HP);
      }
    } catch (e) { }
  }());

  /* 2. The window's members are its own properties, as in every browser.
   * Copied rather than moved: under the Duktape bridge Window.prototype
   * was shared by the frames of a heap, and each frame's run of this file
   * gave its own window the same own set. */
  (function () {
    var wp = global.Window && global.Window.prototype;
    var names, i, k, d;

    if (!wp || Object.getPrototypeOf(global) !== wp) {
      return;
    }
    try { names = Object.getOwnPropertyNames(wp); } catch (e) { return; }
    for (i = 0; i < names.length; i++) {
      k = names[i];
      if (k === 'constructor' || k === 'toString' || hasOwn(global, k)) {
        continue;
      }
      try {
        d = Object.getOwnPropertyDescriptor(wp, k);
        if (d) {
          Object.defineProperty(global, k, d);
        }
      } catch (e) { }
    }
  }());

  /* 3. navigator, as Firefox 153 on Linux answers it. */
  (function () {
    var nav = global.navigator;
    var np = proto('Navigator');
    var plugins = null, mimes = null;

    if (!nav || !np) {
      return;
    }
    drop(np, ['registerContentHandler', 'unregisterContentHandler',
              'isContentHandlerRegistered', 'isProtocolHandlerRegistered',
              'unregisterProtocolHandler', 'yieldForStorageUpdates',
              'toString']);
    defGetter(np, 'appVersion', function () { return '5.0 (X11)'; }, true);
    defGetter(np, 'oscpu', function () { return 'Linux x86_64'; });
    defGetter(np, 'buildID', function () { return '20181001000000'; });
    defGetter(np, 'pdfViewerEnabled', function () { return true; });
    /* One logical processor is what a script can use here, but "1" is a
     * value almost no desktop Firefox reports any more and one of the
     * first things a bot score looks at; 2 is the smallest common answer,
     * and page code that sizes a worker pool by it stays modest. */
    defGetter(np, 'hardwareConcurrency', function () { return 2; }, true);
    defGetter(np, 'globalPrivacyControl', function () { return false; });
    if (typeof nav.sendBeacon === 'function') {
      try {
        Object.defineProperty(nav.sendBeacon, 'length',
                              { value: 1, configurable: true });
      } catch (e) { }
    }
    (function () {
      var langs = null;
      defGetter(np, 'languages', function () {
        if (langs === null) {
          var first = String(nav.language || 'en-US');
          var base = first.split('-')[0];
          langs = base !== first ? [first, base] : [first];
          Object.freeze(langs);
        }
        return langs;
      }, true);
    }());

    /* The PDF viewer, listed under the five names Firefox gives it. */
    var PLUGIN_NAMES = ['PDF Viewer', 'Chrome PDF Viewer',
                        'Chromium PDF Viewer', 'Microsoft Edge PDF Viewer',
                        'WebKit built-in PDF'];
    var SLOT = '\x01\x01NSK_plug';
    var PA = proto('PluginArray'), MA = proto('MimeTypeArray');
    var PP = proto('Plugin'), MP = proto('MimeType');

    function slot(o) { return o && o[SLOT]; }
    /* Forced: the binding's Plugin and MimeType already carry these as
     * accessors that answer nothing, and the list above would read as five
     * nameless plugins. */
    if (PP) {
      defGetter(PP, 'name', function () {
        var s = slot(this); return s ? s.name : undefined; }, true);
      defGetter(PP, 'filename',
                function () { return 'internal-pdf-viewer'; }, true);
      defGetter(PP, 'description',
                function () { return 'Portable Document Format'; }, true);
      defGetter(PP, 'length', function () { return 2; }, true);
    }
    if (MP) {
      defGetter(MP, 'type', function () {
        var s = slot(this); return s ? s.type : undefined; }, true);
      defGetter(MP, 'description',
                function () { return 'Portable Document Format'; }, true);
      defGetter(MP, 'suffixes', function () { return 'pdf'; }, true);
      defGetter(MP, 'enabledPlugin', function () {
        var s = slot(this); return s ? s.plugin : null; }, true);
    }
    function hide(o, k, v) {
      Object.defineProperty(o, k, { value: v, enumerable: false,
                                    writable: false, configurable: false });
    }
    function build() {
      var i, p, m, mt = [];

      plugins = Object.create(PA || OP);
      mimes = Object.create(MA || OP);
      ['application/pdf', 'text/pdf'].forEach(function (t, j) {
        m = Object.create(MP || OP);
        hide(m, SLOT, { type: t, plugin: null });
        mt.push(m);
      });
      for (i = 0; i < PLUGIN_NAMES.length; i++) {
        p = Object.create(PP || OP);
        hide(p, SLOT, { name: PLUGIN_NAMES[i] });
        Object.defineProperty(p, 0, { value: mt[0], enumerable: true });
        Object.defineProperty(p, 1, { value: mt[1], enumerable: true });
        hide(p, 'application/pdf', mt[0]);
        hide(p, 'text/pdf', mt[1]);
        Object.defineProperty(plugins, i, { value: p, enumerable: true });
      }
      for (i = 0; i < PLUGIN_NAMES.length; i++) {
        hide(plugins, PLUGIN_NAMES[i], plugins[i]);
      }
      mt[0][SLOT].plugin = plugins[0];
      mt[1][SLOT].plugin = plugins[0];
      Object.defineProperty(mimes, 0, { value: mt[0], enumerable: true });
      Object.defineProperty(mimes, 1, { value: mt[1], enumerable: true });
      hide(mimes, 'application/pdf', mt[0]);
      hide(mimes, 'text/pdf', mt[1]);
    }
    function listProto(lp, len) {
      if (!lp) {
        return;
      }
      defGetter(lp, 'length', function () { return len; }, true);
      try {
        Object.defineProperty(lp, 'item', { value: function item(i) {
          var v = this[i >>> 0];
          return v === undefined ? null : v;
        }, writable: true, enumerable: true, configurable: true });
        Object.defineProperty(lp, 'namedItem', { value: function namedItem(n) {
          n = String(n);
          return (hasOwn(this, n) && !/^\d+$/.test(n)) ? this[n] : null;
        }, writable: true, enumerable: true, configurable: true });
      } catch (e) { }
    }
    listProto(PA, PLUGIN_NAMES.length);
    listProto(MA, 2);
    if (PA && !hasOwn(PA, 'refresh')) {
      try {
        Object.defineProperty(PA, 'refresh', { value: function refresh() {},
          writable: true, enumerable: true, configurable: true });
      } catch (e) { }
    }
    if (PP) {
      listProto(PP, 2);
      defGetter(PP, 'length', function () { return 2; }, true);
    }
    defGetter(np, 'plugins', function () {
      if (plugins === null) { build(); }
      return plugins;
    }, true);
    defGetter(np, 'mimeTypes', function () {
      if (mimes === null) { build(); }
      return mimes;
    }, true);
  }());

  /* 4. The Gecko members of events. */
  (function () {
    var EP = proto('Event'), UP = proto('UIEvent'), MEP = proto('MouseEvent');

    if (EP) {
      defGetter(EP, 'originalTarget', function () { return this.target; });
      defGetter(EP, 'explicitOriginalTarget',
                function () { return this.target; });
      defGetter(EP, 'composed', function () { return false; });
      if (!('returnValue' in EP)) {
        try {
          Object.defineProperty(EP, 'returnValue', {
            get: namedGetter('returnValue',
                             function () { return !this.defaultPrevented; }),
            set: function (v) { if (!v) { this.preventDefault(); } },
            enumerable: true, configurable: true
          });
        } catch (e) { }
      }
      if (!('cancelBubble' in EP)) {
        try {
          Object.defineProperty(EP, 'cancelBubble', {
            get: namedGetter('cancelBubble', function () { return false; }),
            set: function (v) { if (v) { this.stopPropagation(); } },
            enumerable: true, configurable: true
          });
        } catch (e) { }
      }
      [['ALT_MASK', 1], ['CONTROL_MASK', 2], ['SHIFT_MASK', 4],
       ['META_MASK', 8]].forEach(function (c) {
        defConst(EP, c[0], c[1]);
        defConst(global.Event, c[0], c[1]);
      });
    }
    if (UP) {
      defGetter(UP, 'layerX', function () {
        return typeof this.pageX === 'number' ? this.pageX : 0;
      });
      defGetter(UP, 'layerY', function () {
        return typeof this.pageY === 'number' ? this.pageY : 0;
      });
      defGetter(UP, 'which', function () {
        if (typeof this.button === 'number') { return this.button + 1; }
        return this.keyCode || this.charCode || 0;
      });
      defGetter(UP, 'rangeParent', function () { return null; });
      defGetter(UP, 'rangeOffset', function () { return 0; });
      defConst(UP, 'SCROLL_PAGE_UP', -32768);
      defConst(UP, 'SCROLL_PAGE_DOWN', 32768);
      defConst(global.UIEvent, 'SCROLL_PAGE_UP', -32768);
      defConst(global.UIEvent, 'SCROLL_PAGE_DOWN', 32768);
    }
    if (MEP) {
      defGetter(MEP, 'mozPressure', function () { return 0; });
      defGetter(MEP, 'mozInputSource', function () { return 1; });
      defGetter(MEP, 'movementX', function () { return 0; });
      defGetter(MEP, 'movementY', function () { return 0; });
      [['MOZ_SOURCE_UNKNOWN', 0], ['MOZ_SOURCE_MOUSE', 1],
       ['MOZ_SOURCE_PEN', 2], ['MOZ_SOURCE_ERASER', 3],
       ['MOZ_SOURCE_CURSOR', 4], ['MOZ_SOURCE_TOUCH', 5],
       ['MOZ_SOURCE_KEYBOARD', 6]].forEach(function (c) {
        defConst(MEP, c[0], c[1]);
        defConst(global.MouseEvent, c[0], c[1]);
      });
      if (!hasOwn(MEP, 'initNSMouseEvent') &&
          typeof MEP.initMouseEvent === 'function') {
        try {
          Object.defineProperty(MEP, 'initNSMouseEvent', {
            value: function initNSMouseEvent() {
              return this.initMouseEvent.apply(this,
                Array.prototype.slice.call(arguments, 0, 15));
            }, writable: true, enumerable: true, configurable: true });
        } catch (e) { }
      }
    }
  }());

  /* 4b. Fullscreen, Gecko spellings included. Nothing here can go
   * fullscreen, so the element is always null and a request is refused --
   * but the members exist in every Firefox, and their absence is one of the
   * ways an engine that only claims to be Gecko shows. */
  (function () {
    var DP = proto('Document'), EP = proto('Element'), HP = proto('HTMLElement');
    var refuse = function () {
      return Promise.reject(new TypeError('Fullscreen request denied'));
    };

    defGetter(DP, 'fullscreenElement', function () { return null; });
    defGetter(DP, 'fullscreenEnabled', function () { return false; });
    defGetter(DP, 'fullscreen', function () { return false; });
    defGetter(DP, 'mozFullScreen', function () { return false; });
    defGetter(DP, 'mozFullScreenElement', function () { return null; });
    defGetter(DP, 'mozFullScreenEnabled', function () { return false; });
    [['exitFullscreen', DP, function exitFullscreen() { return refuse(); }],
     ['mozCancelFullScreen', DP, function mozCancelFullScreen() {}],
     ['requestFullscreen', EP, function requestFullscreen() { return refuse(); }],
     ['mozRequestFullScreen', HP, function mozRequestFullScreen() {}]
    ].forEach(function (m) {
      if (m[1] && !(m[0] in m[1])) {
        try {
          Object.defineProperty(m[1], m[0], { value: m[2], writable: true,
                                              enumerable: true,
                                              configurable: true });
        } catch (e) { }
      }
    });
  }());

  /* 5. screen: Firefox reports 24-bit colour on any display, and has
   * screen.orientation. */
  (function () {
    var SP = proto('Screen');

    if (!SP) {
      return;
    }
    defGetter(SP, 'colorDepth', function () { return 24; }, true);
    defGetter(SP, 'pixelDepth', function () { return 24; }, true);
    if (!('orientation' in SP) && typeof global.EventTarget === 'function') {
      var SO = global.ScreenOrientation;
      var orient = null;

      if (typeof SO !== 'function') {
        SO = function ScreenOrientation() {
          throw new TypeError('Illegal constructor.');
        };
        try {
          SO.prototype = Object.create(global.EventTarget.prototype);
          Object.defineProperty(SO.prototype, 'constructor',
            { value: SO, writable: true, configurable: true });
          if (TAG) {
            Object.defineProperty(SO.prototype, TAG,
              { value: 'ScreenOrientation', configurable: true });
          }
          defGetter(SO.prototype, 'type',
                    function () { return 'landscape-primary'; });
          defGetter(SO.prototype, 'angle', function () { return 0; });
          Object.defineProperty(SO.prototype, 'lock', {
            value: function lock() {
              return Promise.reject(new DOMException(
                'The operation is not supported.', 'NotSupportedError'));
            }, writable: true, enumerable: true, configurable: true });
          Object.defineProperty(SO.prototype, 'unlock', {
            value: function unlock() {}, writable: true, enumerable: true,
            configurable: true });
          Object.defineProperty(SO.prototype, 'onchange', {
            value: null, writable: true, enumerable: true,
            configurable: true });
          Object.defineProperty(global, 'ScreenOrientation', {
            value: SO, writable: true, enumerable: false,
            configurable: true });
        } catch (e) { }
      }
      defGetter(SP, 'orientation', function () {
        if (orient === null) {
          try {
            orient = new global.EventTarget();
            Object.setPrototypeOf(orient, SO.prototype);
          } catch (e) {
            orient = Object.create(SO.prototype);
          }
        }
        return orient;
      });
    }
  }());

  /* 6. console is a namespace object with its methods and nothing else. */
  (function () {
    var c = global.console;
    var own, i;

    if (!c || typeof c !== 'object') {
      return;
    }
    try { own = Object.getOwnPropertyNames(OP); } catch (e) { own = []; }
    for (i = 0; i < own.length; i++) {
      if (own[i] !== '__proto__' && hasOwn(c, own[i]) &&
          c[own[i]] === OP[own[i]]) {
        try { delete c[own[i]]; } catch (e) { }
      }
    }
    ['clear', 'dirxml', 'exception', 'profile', 'profileEnd']
      .forEach(function (n) {
        if (typeof c[n] !== 'function') {
          var fn = n === 'exception' && typeof c.error === 'function' ?
            { exception: function () { return c.error.apply(c, arguments); } }
              .exception :
            { [n]: function () {} }[n];
          try {
            Object.defineProperty(c, n, { value: fn, writable: true,
              enumerable: true, configurable: true });
          } catch (e) { }
        }
      });
  }());

  /* 7. performance.now() at Firefox's 1 ms resolution. */
  (function () {
    var PP = proto('Performance');
    var orig = PP && PP.now;

    if (typeof orig !== 'function' || orig['\x01\x01NSK_1ms']) {
      return;
    }
    var now = function now() { return Math.floor(orig.call(this)); };
    try {
      Object.defineProperty(now, '\x01\x01NSK_1ms', { value: true });
      Object.defineProperty(PP, 'now', { value: now, writable: true,
        enumerable: true, configurable: true });
    } catch (e) { }
    /* The engine puts now() on the instance, which shadowed the clamp
     * above: performance.now() kept microseconds, and Cloudflare's worker
     * measures exactly that step. Firefox's performance has no own keys. */
    try {
      if (global.performance && hasOwn(global.performance, 'now')) {
        delete global.performance.now;
      }
    } catch (e) { }
  }());

  /* 8. The language: QuickJS-ng's proposals out, Firefox's Atomics in. */
  (function () {
    if (typeof global.SharedArrayBuffer === 'function' &&
        !global.crossOriginIsolated) {
      try { delete global.SharedArrayBuffer; } catch (e) { }
      if (global.Window && global.Window.prototype) {
        try { delete global.Window.prototype.SharedArrayBuffer; } catch (e) { }
      }
    }
    try {
      var IP = Object.getPrototypeOf(Object.getPrototypeOf([][Symbol.iterator]()));
      drop(IP, ['chunks', 'windows', 'join', 'includes']);
    } catch (e) { }
    drop(proto('ArrayBuffer'),
         ['immutable', 'sliceToImmutable', 'transferToImmutable']);
    drop(Function.prototype, ['fileName', 'lineNumber', 'columnNumber']);

    if (global.BigInt && !hasOwn(BigInt.prototype, 'toLocaleString')) {
      try {
        Object.defineProperty(BigInt.prototype, 'toLocaleString', {
          value: function toLocaleString() {
            var s = BigInt.prototype.toString.call(this);
            var neg = s.charAt(0) === '-';
            var d = neg ? s.slice(1) : s;
            var out = '';
            while (d.length > 3) {
              out = ',' + d.slice(-3) + out;
              d = d.slice(0, -3);
            }
            return (neg ? '-' : '') + d + out;
          }, writable: true, enumerable: false, configurable: true });
      } catch (e) { }
    }

    if (typeof global.Atomics === 'undefined') {
      var A = {};
      var int = function (ta) {
        var t = Object.prototype.toString.call(ta);
        if (!/^\[object (Big)?(Ui|I)nt(8|16|32|64)Array\]$/.test(t)) {
          throw new TypeError('invalid array type for the operation');
        }
        return ta;
      };
      var rmw = function (name, op) {
        A[name] = { [name]: function (ta, i, v) {
          int(ta);
          var old = ta[i];
          ta[i] = op(old, v);
          return old;
        } }[name];
      };
      rmw('add', function (a, b) { return a + b; });
      rmw('sub', function (a, b) { return a - b; });
      rmw('and', function (a, b) { return a & b; });
      rmw('or', function (a, b) { return a | b; });
      rmw('xor', function (a, b) { return a ^ b; });
      rmw('exchange', function (a, b) { return b; });
      A.compareExchange = function compareExchange(ta, i, expected, v) {
        int(ta);
        var old = ta[i];
        if (old == expected) { ta[i] = v; }
        return old;
      };
      A.load = function load(ta, i) { int(ta); return ta[i]; };
      A.store = function store(ta, i, v) { int(ta); ta[i] = v; return ta[i]; };
      A.isLockFree = function isLockFree(n) {
        return n === 1 || n === 2 || n === 4 || n === 8;
      };
      A.notify = function notify(ta) { int(ta); return 0; };
      A.wait = function wait() {
        throw new TypeError('waiting is not allowed on this thread');
      };
      A.waitAsync = function waitAsync() {
        throw new TypeError('waiting is not allowed on this thread');
      };
      A.pause = function pause() {};
      Object.keys(A).forEach(function (k) {
        Object.defineProperty(A, k, { enumerable: false });
      });
      if (TAG) {
        Object.defineProperty(A, TAG, { value: 'Atomics', configurable: true });
      }
      try {
        Object.defineProperty(global, 'Atomics', { value: A, writable: true,
          enumerable: false, configurable: true });
      } catch (e) { }
    }
  }());

  /* 9. Stray own toString()s the generated bindings give some prototypes;
   * only interfaces with a stringifier have one in a browser. */
  drop(proto('EventTarget'), ['toString']);
  drop(proto('HTMLDocument'), ['toString']);
  drop(proto('Document'), ['toString']);
  drop(proto('Window'), ['toString']);
}(this));
} catch (e) { }

/* ---- the Firefox 153 global object ---------------------------------------
 *
 * google.com/search's BotGuard (traced with quickjs.c's BGPROP, 2026-09-28)
 * reads window.CSSPositionTryDescriptors, ViewTransitionTypeSet,
 * RTCPeerConnection, SVGFEImageElement, GamepadPose and VideoTrack: which
 * interfaces exist dates an engine, and the five first are in Firefox 153
 * while the last is not. Here they were the other way round. This section
 * brings the set of global names to the real Firefox 153's (taken from it on
 * the build host): absent interfaces are added, names no Firefox has are
 * removed.
 *
 * An added interface is what Firefox shows for one it will not let script
 * construct: a function that throws "Illegal constructor", a prototype
 * tagged with the name and chained to the family's base. That is only safe
 * where nothing keys working code on the name existing, so interfaces that
 * page code feature-detects and then USES are left out on purpose -- a stub
 * there would turn a clean fallback into a TypeError: WebCodecs, Temporal,
 * URLPattern, the Navigation API, Trusted Types, cookieStore, the
 * Scheduler, SharedWorker, EME, MediaSession/MediaMetadata, WebAuthn,
 * WebTransport, MediaStream/MediaRecorder, byte streams. Event interfaces
 * are made constructible (they are in Firefox), as is Option; Notification
 * and ReportingObserver get the small real behaviour pages rely on.
 *
 * window.outerWidth/outerHeight answered the viewport size, and outer ==
 * inner is how a headless browser gives itself away; a real window's outer
 * size includes its frame and toolbars.
 */
try {
(function (global) {
  var OP = Object.prototype;
  var TAG = typeof Symbol === 'function' ? Symbol.toStringTag : null;
  var hasOwn = function (o, k) {
    try { return OP.hasOwnProperty.call(o, k); } catch (e) { return false; }
  };
  function has(n) {
    return hasOwn(global, n) ||
      (global.Window && hasOwn(global.Window.prototype, n));
  }
  function put(n, v) {
    try {
      Object.defineProperty(global, n, { value: v, writable: true,
                                         enumerable: false,
                                         configurable: true });
    } catch (e) { }
  }
  function tag(p, n) {
    if (TAG && p && !hasOwn(p, TAG)) {
      try {
        Object.defineProperty(p, TAG, { value: n, configurable: true });
      } catch (e) { }
    }
  }
  function baseFor(n) {
    var b = null;

    if (/Event$/.test(n)) { b = 'Event'; }
    else if (/^SVG.*Element$/.test(n)) { b = 'SVGElement'; }
    else if (/^HTML.*Element$/.test(n) || n === 'MathMLElement') {
      b = n === 'MathMLElement' ? 'Element' : 'HTMLElement';
    }
    else if (/^CSS.*Rule$/.test(n)) { b = 'CSSRule'; }
    else if (/Node$/.test(n) && n !== 'AudioNode') { b = 'AudioNode'; }
    else if (/^(RTCPeerConnection|RTCDataChannel|RTCDtlsTransport|RTCIceTransport|RTCSctpTransport|RTCDTMFSender|MIDIAccess|MIDIPort|MIDIInput|MIDIOutput|Notification|ServiceWorker|ServiceWorkerContainer|ServiceWorkerRegistration|SpeechSynthesis|SpeechSynthesisUtterance|WakeLockSentinel|Clipboard|FontFaceSet|PictureInPictureWindow|Serial|SerialPort|GPUDevice|MediaDevices|MediaQueryList|BaseAudioContext|AudioWorkletNode|DocumentPictureInPicture|ViewTransition)$/.test(n)) {
      b = 'EventTarget';
    }
    if (n === 'MIDIInput' || n === 'MIDIOutput') { b = 'MIDIPort'; }
    if (n === 'AudioScheduledSourceNode') { b = 'AudioNode'; }
    if (/^(AudioBufferSourceNode|ConstantSourceNode|OscillatorNode)$/.test(n)) {
      b = 'AudioScheduledSourceNode';
    }
    if (n === 'OfflineAudioContext') { b = 'BaseAudioContext'; }
    if (/^SVGFE.*Element$|^SVGFilterPrimitive/.test(n)) { b = 'SVGElement'; }
    if (/^(SVGAnimateMotionElement|SVGAnimateTransformElement|SVGSetElement)$/.test(n)) {
      b = 'SVGAnimationElement';
    }
    if (n === 'SVGTextPositioningElement') { b = 'SVGTextContentElement'; }
    if (n === 'CSSStyleProperties') { b = 'CSSStyleDeclaration'; }
    if (/Descriptors$/.test(n)) { b = 'CSSStyleDeclaration'; }
    if (n === 'StaticRange') { b = 'AbstractRange'; }
    if (/^(CSSAnimation|CSSTransition)$/.test(n)) { b = 'Animation'; }
    if (n === 'KeyframeEffect') { b = 'AnimationEffect'; }
    if (n === 'DocumentTimeline') { b = 'AnimationTimeline'; }
    if (/^(FileSystemFileHandle|FileSystemDirectoryHandle)$/.test(n)) {
      b = 'FileSystemHandle';
    }
    if (/^(FileSystemFileEntry|FileSystemDirectoryEntry)$/.test(n)) {
      b = 'FileSystemEntry';
    }
    if (/^GPU.*Error$/.test(n) && n !== 'GPUError') { b = 'GPUError'; }
    if (n === 'CSPViolationReportBody' ||
        n === 'IntegrityViolationReportBody') { b = 'ReportBody'; }
    return b;
  }
  function illegal(n) {
    var f = { [n]: function () {
      throw new TypeError('Illegal constructor.');
    } }[n];
    return f;
  }
  function eventCtor(n, base) {
    var B = global[base] || global.Event;
    return { [n]: function (type, init) {
      if (!new.target) {
        throw new TypeError(n + " constructor: 'new' is required");
      }
      if (arguments.length < 1) {
        throw new TypeError(n + ' constructor: At least 1 argument ' +
                            'required, but only 0 passed');
      }
      var e = new B(type, init);
      Object.setPrototypeOf(e, new.target.prototype);
      if (init && typeof init === 'object') {
        for (var k in init) {
          if (!(k in e)) {
            try {
              Object.defineProperty(e, k, { value: init[k],
                                            enumerable: true });
            } catch (x) { }
          }
        }
      }
      return e;
    } }[n];
  }
  function makeIface(n, pending) {
    var baseName = baseFor(n);
    var base, f, p;

    if (baseName && !has(baseName) && pending[baseName]) {
      makeIface(baseName, pending);
    }
    base = baseName ? global[baseName] : null;
    f = /Event$/.test(n) && typeof base === 'function' ?
        eventCtor(n, baseName) : illegal(n);
    p = Object.create(base && base.prototype ? base.prototype : OP);
    Object.defineProperty(p, 'constructor',
      { value: f, writable: true, configurable: true });
    tag(p, n);
    Object.defineProperty(f, 'prototype',
      { value: p, writable: false, configurable: false });
    if (base && typeof base === 'function') {
      try { Object.setPrototypeOf(f, base); } catch (e) { }
    }
    put(n, f);
    delete pending[n];
  }

  var ADD = ('AbstractRange AnalyserNode AnimationEffect AnimationEvent ' +
    'AnimationPlaybackEvent AnimationTimeline AudioBufferSourceNode ' +
    'AudioDestinationNode AudioListener AudioParamMap AudioProcessingEvent ' +
    'AudioScheduledSourceNode AudioWorklet AudioWorkletNode BaseAudioContext ' +
    'BiquadFilterNode BlobEvent CSPViolationReportBody CSSAnimation ' +
    'CSSContainerRule CSSFontFaceDescriptors CSSKeyframeRule ' +
    'CSSKeyframesRule CSSLayerBlockRule CSSLayerStatementRule ' +
    'CSSMozDocumentRule CSSNestedDeclarations CSSPageDescriptors ' +
    'CSSPositionTryDescriptors CSSPositionTryRule CSSPropertyRule ' +
    'CSSScopeRule CSSStartingStyleRule CSSTransition ' +
    'CanvasCaptureMediaStream CaretPosition ChannelMergerNode ' +
    'ChannelSplitterNode Clipboard ClipboardEvent CommandEvent ' +
    'ConstantSourceNode ContentVisibilityAutoStateChangeEvent ConvolverNode ' +
    'CustomElementRegistry CustomStateSet DOMQuad DOMRectList DOMStringList ' +
    'DataTransfer DataTransferItem DataTransferItemList DelayNode ' +
    'DeviceMotionEvent DeviceOrientationEvent Directory ' +
    'DocumentPictureInPicture DocumentPictureInPictureEvent ' +
    'DocumentTimeline DragEvent DynamicsCompressorNode EventCounts ' +
    'FileSystem FileSystemDirectoryEntry FileSystemDirectoryHandle ' +
    'FileSystemDirectoryReader FileSystemEntry FileSystemFileEntry ' +
    'FileSystemFileHandle FileSystemHandle FileSystemWritableFileStream ' +
    'FontFaceSet FontFaceSetLoadEvent FormDataEvent FragmentDirective ' +
    'GPU GPUAdapter GPUAdapterInfo GPUBindGroup GPUBindGroupLayout ' +
    'GPUBuffer GPUBufferUsage GPUCanvasContext GPUColorWrite ' +
    'GPUCommandBuffer GPUCommandEncoder GPUCompilationInfo ' +
    'GPUCompilationMessage GPUComputePassEncoder GPUComputePipeline ' +
    'GPUDevice GPUDeviceLostInfo GPUError GPUExternalTexture ' +
    'GPUInternalError GPUMapMode GPUOutOfMemoryError GPUPipelineError ' +
    'GPUPipelineLayout GPUQuerySet GPUQueue GPURenderBundle ' +
    'GPURenderBundleEncoder GPURenderPassEncoder GPURenderPipeline ' +
    'GPUSampler GPUShaderModule GPUShaderStage GPUSupportedFeatures ' +
    'GPUSupportedLimits GPUTexture GPUTextureUsage GPUTextureView ' +
    'GPUUncapturedErrorEvent GPUValidationError GainNode Gamepad ' +
    'GamepadButton GamepadEvent GamepadHapticActuator GamepadPose ' +
    'HTMLAllCollection HTMLDirectoryElement Highlight HighlightRegistry ' +
    'IDBRecord IDBVersionChangeEvent IIRFilterNode IdleDeadline ImageBitmap ' +
    'ImageBitmapRenderingContext IntegrityViolationReportBody KeyEvent ' +
    'KeyframeEffect LargestContentfulPaint MIDIAccess MIDIConnectionEvent ' +
    'MIDIInput MIDIInputMap MIDIMessageEvent MIDIOutput MIDIOutputMap ' +
    'MIDIPort MathMLElement MediaCapabilities MediaDeviceInfo MediaDevices ' +
    'MediaElementAudioSourceNode MediaStreamAudioDestinationNode ' +
    'MediaStreamAudioSourceNode MediaStreamTrackAudioSourceNode ' +
    'MouseScrollEvent NavigatorLogin OfflineAudioCompletionEvent ' +
    'OscillatorNode PaintRequest PaintRequestList PannerNode ' +
    'PerformanceEventTiming PerformanceNavigation PerformancePaintTiming ' +
    'PerformanceServerTiming PerformanceTiming PeriodicWave ' +
    'PictureInPictureEvent PictureInPictureWindow PopupBlockedEvent ' +
    'PromiseRejectionEvent PushManager PushSubscription ' +
    'PushSubscriptionOptions RTCCertificate RTCDTMFSender ' +
    'RTCDTMFToneChangeEvent RTCDataChannel RTCDataChannelEvent ' +
    'RTCDtlsTransport RTCEncodedAudioFrame RTCEncodedVideoFrame RTCError ' +
    'RTCErrorEvent RTCIceCandidate RTCIceTransport RTCPeerConnection ' +
    'RTCPeerConnectionIceErrorEvent RTCPeerConnectionIceEvent ' +
    'RTCRtpReceiver RTCRtpScriptTransform RTCRtpSender RTCRtpTransceiver ' +
    'RTCSctpTransport RTCSessionDescription RTCStatsReport RTCTrackEvent ' +
    'ReportBody SVGAngle SVGAnimateMotionElement ' +
    'SVGAnimateTransformElement SVGAnimatedAngle SVGAnimatedBoolean ' +
    'SVGAnimatedEnumeration SVGAnimatedInteger SVGAnimatedLength ' +
    'SVGAnimatedLengthList SVGAnimatedNumber SVGAnimatedNumberList ' +
    'SVGAnimatedPreserveAspectRatio SVGAnimatedRect ' +
    'SVGAnimatedTransformList SVGAnimationElement ' +
    'SVGComponentTransferFunctionElement SVGFEBlendElement ' +
    'SVGFEColorMatrixElement SVGFEComponentTransferElement ' +
    'SVGFECompositeElement SVGFEConvolveMatrixElement ' +
    'SVGFEDiffuseLightingElement SVGFEDisplacementMapElement ' +
    'SVGFEDistantLightElement SVGFEDropShadowElement SVGFEFloodElement ' +
    'SVGFEFuncAElement SVGFEFuncBElement SVGFEFuncGElement ' +
    'SVGFEFuncRElement SVGFEGaussianBlurElement SVGFEImageElement ' +
    'SVGFEMergeElement SVGFEMergeNodeElement SVGFEMorphologyElement ' +
    'SVGFEOffsetElement SVGFEPointLightElement SVGFESpecularLightingElement ' +
    'SVGFESpotLightElement SVGFETileElement SVGFETurbulenceElement ' +
    'SVGGradientElement SVGLength SVGLengthList SVGMPathElement SVGMatrix ' +
    'SVGMetadataElement SVGNumber SVGNumberList SVGPoint SVGPointList ' +
    'SVGPreserveAspectRatio SVGRect SVGSetElement SVGStringList ' +
    'SVGTextContentElement SVGTextPositioningElement SVGTransform ' +
    'SVGTransformList SVGUnitTypes ScriptProcessorNode ScrollAreaEvent ' +
    'Serial SerialPort ServiceWorker ServiceWorkerContainer ' +
    'ServiceWorkerRegistration SpeechSynthesis SpeechSynthesisErrorEvent ' +
    'SpeechSynthesisUtterance SpeechSynthesisVoice StaticRange ' +
    'StereoPannerNode StorageManager TextEvent TimeEvent ToggleEvent ' +
    'TransitionEvent VTTRegion VideoPlaybackQuality ViewTransition ' +
    'ViewTransitionTypeSet WGSLLanguageFeatures WakeLock WakeLockSentinel ' +
    'WaveShaperNode WebGLActiveInfo WebGLBuffer WebGLContextEvent ' +
    'WebGLFramebuffer WebGLProgram WebGLQuery WebGLRenderbuffer ' +
    'WebGLSampler WebGLShader WebGLShaderPrecisionFormat WebGLSync ' +
    'WebGLTexture WebGLTransformFeedback WebGLUniformLocation ' +
    'WebGLVertexArrayObject Worklet XSLTProcessor').split(' ');

  var pending = {}, i;
  for (i = 0; i < ADD.length; i++) {
    if (!has(ADD[i])) {
      pending[ADD[i]] = true;
    }
  }
  for (i = 0; i < ADD.length; i++) {
    if (pending[ADD[i]]) {
      try { makeIface(ADD[i], pending); } catch (e) { }
    }
  }

  /* Option(text, value, defaultSelected, selected): a named constructor
   * pages use to fill a <select>. */
  if (!has('Option') && global.document && global.HTMLOptionElement) {
    var Option = function Option(text, value, defaultSelected, selected) {
      if (!new.target) {
        throw new TypeError("Option constructor: 'new' is required");
      }
      var o = global.document.createElement('option');
      if (text !== undefined) { o.text = String(text); }
      if (value !== undefined) { o.value = String(value); }
      if (defaultSelected) { o.defaultSelected = true; }
      if (selected) { o.selected = true; }
      return o;
    };
    Object.defineProperty(Option, 'prototype', {
      value: global.HTMLOptionElement.prototype, writable: false });
    put('Option', Option);
  }

  /* Notification: the interface exists in Firefox whatever the permission;
   * a page reads Notification.permission before it asks for anything. */
  if (!has('Notification')) {
    try {
      var N = illegal('Notification');
      N.prototype = Object.create(global.EventTarget ?
                                  global.EventTarget.prototype : OP);
      Object.defineProperty(N.prototype, 'constructor',
        { value: N, writable: true, configurable: true });
      tag(N.prototype, 'Notification');
      Object.defineProperty(N, 'permission', {
        get: Object.getOwnPropertyDescriptor(
          { get permission() { return 'default'; } }, 'permission').get,
        enumerable: true, configurable: true });
      Object.defineProperty(N, 'maxActions', {
        get: Object.getOwnPropertyDescriptor(
          { get maxActions() { return 0; } }, 'maxActions').get,
        enumerable: true, configurable: true });
      N.requestPermission = function requestPermission(cb) {
        if (typeof cb === 'function') {
          setTimeout(function () { cb('denied'); }, 0);
        }
        return Promise.resolve('denied');
      };
      put('Notification', N);
    } catch (e) { }
  }

  /* ReportingObserver: Sentry and friends construct one when it exists. */
  if (!has('ReportingObserver')) {
    try {
      var RO = function ReportingObserver(cb) {
        if (!new.target) {
          throw new TypeError("ReportingObserver constructor: 'new' is " +
                              'required');
        }
        if (typeof cb !== 'function') {
          throw new TypeError('ReportingObserver constructor: Argument 1 ' +
                              'is not callable.');
        }
      };
      RO.prototype.observe = function observe() {};
      RO.prototype.disconnect = function disconnect() {};
      RO.prototype.takeRecords = function takeRecords() { return []; };
      tag(RO.prototype, 'ReportingObserver');
      put('ReportingObserver', RO);
    } catch (e) { }
  }

  /* InstallTrigger: still an object in Firefox 153, and the oldest
   * "is this Firefox" test there is. */
  if (!has('InstallTrigger')) {
    var IT = {};
    tag(IT, 'InstallTriggerImpl');
    put('InstallTrigger', IT);
  }

  /* The lower-case globals of Firefox's window. */
  function lower(n, v) {
    if (!has(n)) {
      put(n, v);
    }
  }
  /* [Replaceable], as Firefox has these: assigning to one (BotGuard
   * assigns `event` from sloppy code, sixty times a run) replaces the
   * accessor with a plain value instead of throwing "no setter". */
  function replaceable(n, fn) {
    var d = Object.getOwnPropertyDescriptor({
      get [n]() { return fn.call(this); },
      set [n](v) {
        Object.defineProperty(this, n, { value: v, writable: true,
                                         enumerable: true,
                                         configurable: true });
      }
    }, n);
    return { get: d.get, set: d.set, enumerable: true, configurable: true };
  }
  function lowerGet(n, fn) {
    if (!has(n)) {
      try {
        Object.defineProperty(global, n, replaceable(n, fn));
      } catch (e) { }
    }
  }
  lowerGet('clientInformation', function () { return global.navigator; });
  lowerGet('crossOriginIsolated', function () { return false; });
  lowerGet('originAgentCluster', function () { return false; });
  lowerGet('fullScreen', function () { return false; });
  lowerGet('event', function () { return undefined; });
  lowerGet('mozInnerScreenX', function () { return global.screenX || 0; });
  lowerGet('mozInnerScreenY', function () {
    return (global.screenY || 0) + (global.outerHeight - global.innerHeight);
  });
  lowerGet('scrollMaxX', function () {
    var d = global.document && global.document.documentElement;
    return d ? Math.max(0, d.scrollWidth - global.innerWidth) : 0;
  });
  lowerGet('scrollMaxY', function () {
    var d = global.document && global.document.documentElement;
    return d ? Math.max(0, d.scrollHeight - global.innerHeight) : 0;
  });
  lower('dump', function dump(s) {
    if (global.console && global.console.log) { global.console.log(s); }
  });
  lower('find', function find() { return false; });
  lower('getDefaultComputedStyle', function getDefaultComputedStyle(el, p) {
    return global.getComputedStyle(el, p);
  });
  lower('reportError', function reportError(e) {
    if (arguments.length < 1) {
      throw new TypeError('Window.reportError: At least 1 argument ' +
                          'required, but only 0 passed');
    }
    setTimeout(function () { throw e; }, 0);
  });
  lower('scrollByLines', function scrollByLines(n) {
    global.scrollBy(0, (n | 0) * 19);
  });
  lower('scrollByPages', function scrollByPages(n) {
    global.scrollBy(0, (n | 0) * global.innerHeight);
  });
  lower('setResizable', function setResizable() {});
  lower('updateCommands', function updateCommands() {});
  if (!has('netscape')) {
    var ns = { security: { PrivilegeManager: {
      enablePrivilege: function enablePrivilege() {
        throw new Error('Permission denied');
      } } } };
    put('netscape', ns);
  }
  ('onanimationcancel onanimationend onanimationiteration onanimationstart ' +
   'onauxclick onbeforeinput onbeforematch onbeforetoggle oncommand ' +
   'oncontentvisibilityautostatechange oncontextlost oncontextrestored ' +
   'oncopy oncut ondevicemotion ondeviceorientation ' +
   'ondeviceorientationabsolute onformdata ongamepadconnected ' +
   'ongamepaddisconnected onmessageerror onmozfullscreenchange ' +
   'onmozfullscreenerror onpaste onpointerrawupdate onrejectionhandled ' +
   'onscrollend onsecuritypolicyviolation onselectionchange onselectstart ' +
   'onslotchange ontransitioncancel ontransitionend ontransitionrun ' +
   'ontransitionstart onunhandledrejection onwebkitanimationend ' +
   'onwebkitanimationiteration onwebkitanimationstart ' +
   'onwebkittransitionend').split(' ').forEach(function (n) {
     if (!has(n)) {
       try {
         Object.defineProperty(global, n, { value: null, writable: true,
                                            enumerable: true,
                                            configurable: true });
       } catch (e) { }
     }
   });

  /* Names no Firefox has. */
  ['AudioTrack', 'AudioTrackList', 'VideoTrack', 'VideoTrackList',
   'CSSMatrix', 'CSSMarginRule', 'Console', 'DOMSettableTokenList',
   'EventListener', 'HTMLAppletElement', 'HTMLTableDataCellElement',
   'HTMLTableHeaderCellElement', 'MutationEvent', 'applicationCache',
   'onautocomplete', 'onautocompleteerror', 'onshow', 'onsort', 'null'
  ].forEach(function (n) {
    try { delete global[n]; } catch (e) { }
    if (global.Window && global.Window.prototype) {
      try { delete global.Window.prototype[n]; } catch (e) { }
    }
  });

  /* The outer size is the window's, frame and toolbars included. The
   * frontend's window is maximised to the work area, so that is the screen's
   * available area -- never less than the viewport. */
  (function () {
    var scr = global.screen;
    function outer(inner, avail) {
      var a = scr ? scr[avail] : 0;
      return Math.max(inner, a | 0);
    }
    [['outerWidth', 'innerWidth', 'availWidth'],
     ['outerHeight', 'innerHeight', 'availHeight']].forEach(function (d) {
      try {
        Object.defineProperty(global, d[0], replaceable(d[0], function () {
          return outer(global[d[1]], d[2]);
        }));
      } catch (e) { }
    });
  }());
}(this));
} catch (e) { }

/* ---- the interfaces Firefox 153 has and this browser does not ----------
 *
 * google.com/search's BotGuard reads a random handful of window interfaces
 * each run, and a real Firefox 153 has these. One run of it asked for
 * NavigationPrecommitController -- a name only a 2026 Firefox answers --
 * and got undefined here. Each is built as an interface object shaped
 * exactly like Firefox's (dumped from the real browser, 2026-09-28): the
 * constructor's length, parent interface and prototype chain, and every
 * prototype member with its kind and arity, all refusing, as Firefox's do,
 * to work on an object that is not one of theirs.
 *
 * None of them does anything. They are left out where a page that finds
 * one would take a path that then fails: SharedWorker (Telegram's client
 * moves its whole network layer into one), URLPattern, Sanitizer,
 * CloseWatcher, ClipboardItem, WebTransport, Temporal, and the instances --
 * navigation, cookieStore, scheduler, speechSynthesis -- that an app would
 * go on to use. The static feature probes a page does ask these
 * (VideoDecoder.isConfigSupported(), MediaRecorder.isTypeSupported(),
 * PublicKeyCredential.isUserVerifyingPlatformAuthenticatorAvailable())
 * answer "not supported", so detection lands on the fallback it would take
 * in a browser without the feature.
 */
try {
(function (global) {
  var T = "AudioData;1;;;args;allocationSize:f1,copyTo:f2,clone:f0,close:f0,format:g,sampleRate:g,numberOfFrames:g,numberOfChannels:g,duration:g,timestamp:g;\n" +
    "AudioDecoder;1;EventTarget;EventTarget;args;configure:f1,decode:f1,flush:f0,reset:f0,close:f0,state:g,decodeQueueSize:g,ondequeue:gs;isConfigSupported:f1\n" +
    "AudioEncoder;1;EventTarget;EventTarget;args;configure:f1,encode:f1,flush:f0,reset:f0,close:f0,state:g,encodeQueueSize:g,ondequeue:gs;isConfigSupported:f1\n" +
    "AuthenticatorAssertionResponse;0;AuthenticatorResponse;AuthenticatorResponse;illegal;authenticatorData:g,signature:g,userHandle:g;\n" +
    "AuthenticatorAttestationResponse;0;AuthenticatorResponse;AuthenticatorResponse;illegal;getTransports:f0,getAuthenticatorData:f0,getPublicKey:f0,getPublicKeyAlgorithm:f0,attestationObject:g;\n" +
    "AuthenticatorResponse;0;;;illegal;clientDataJSON:g;\n" +
    "CookieStore;0;EventTarget;EventTarget;illegal;get:f0,getAll:f0,set:f1,delete:f1,onchange:gs;\n" +
    "CookieStoreManager;0;;;illegal;subscribe:f1,getSubscriptions:f0,unsubscribe:f1;\n" +
    "Credential;0;;;illegal;id:g,type:g;\n" +
    "CredentialsContainer;0;;;illegal;get:f0,create:f0,store:f1,preventSilentAccess:f0;\n" +
    "EncodedAudioChunk;1;;;args;copyTo:f1,type:g,timestamp:g,duration:g,byteLength:g;\n" +
    "EncodedVideoChunk;1;;;args;copyTo:f1,type:g,timestamp:g,duration:g,byteLength:g;\n" +
    "ImageDecoder;1;;;args;decode:f0,reset:f0,close:f0,type:g,complete:g,completed:g,tracks:g;isTypeSupported:f1\n" +
    "ImageTrack;0;;;illegal;animated:g,frameCount:g,repetitionCount:g,selected:gs;\n" +
    "ImageTrackList;0;;;illegal;ready:g,length:g,selectedIndex:g,selectedTrack:g;\n" +
    "MediaEncryptedEvent;1;Event;Event;args;initDataType:g,initData:g;\n" +
    "MediaKeyError;0;Event;Event;illegal;systemCode:g;\n" +
    "MediaKeyMessageEvent;2;Event;Event;args;messageType:g,message:g;\n" +
    "MediaKeySession;0;EventTarget;EventTarget;illegal;generateRequest:f2,load:f1,update:f1,close:f0,remove:f0,error:g,sessionId:g,expiration:g,closed:g,keyStatuses:g,onkeystatuseschange:gs,onmessage:gs;\n" +
    "MediaKeyStatusMap;0;;;illegal;has:f1,get:f1,entries:f0,keys:f0,values:f0,forEach:f1,size:g;\n" +
    "MediaKeySystemAccess;0;;;illegal;getConfiguration:f0,createMediaKeys:f0,keySystem:g;\n" +
    "MediaKeys;0;;;illegal;createSession:f0,setServerCertificate:f1,getStatusForPolicy:f0,keySystem:g;\n" +
    "MediaMetadata;0;;;ok;title:gs,artist:gs,album:gs,artwork:gs;\n" +
    "MediaRecorder;1;EventTarget;EventTarget;count;start:f0,stop:f0,pause:f0,resume:f0,requestData:f0,stream:g,mimeType:g,state:g,onstart:gs,onstop:gs,ondataavailable:gs,onpause:gs,onresume:gs,onerror:gs,videoBitsPerSecond:g,audioBitsPerSecond:g;isTypeSupported:f1\n" +
    "MediaRecorderErrorEvent;2;Event;Event;args;error:g;\n" +
    "MediaSession;0;;;illegal;setActionHandler:f2,setPositionState:f0,metadata:gs,playbackState:gs;\n" +
    "MediaStream;0;EventTarget;EventTarget;ok;getAudioTracks:f0,getVideoTracks:f0,getTracks:f0,getTrackById:f1,addTrack:f1,removeTrack:f1,clone:f0,id:g,active:g,onaddtrack:gs,onremovetrack:gs;\n" +
    "MediaStreamEvent;1;Event;Event;args;stream:g;\n" +
    "MediaStreamTrack;0;EventTarget;EventTarget;illegal;clone:f0,stop:f0,getCapabilities:f0,getConstraints:f0,getSettings:f0,applyConstraints:f0,kind:g,id:g,label:g,enabled:gs,muted:g,onmute:gs,onunmute:gs,readyState:g,onended:gs;\n" +
    "MediaStreamTrackEvent;2;Event;Event;args;track:g;\n" +
    "NavigateEvent;2;Event;Event;args;intercept:f0,scroll:f0,navigationType:g,destination:g,canIntercept:g,userInitiated:g,hashChange:g,signal:g,formData:g,downloadRequest:g,info:g,hasUAVisualTransition:g,sourceElement:g;\n" +
    "Navigation;0;EventTarget;EventTarget;illegal;entries:f0,updateCurrentEntry:f1,navigate:f1,reload:f0,traverseTo:f1,back:f0,forward:f0,currentEntry:g,transition:g,activation:g,canGoBack:g,canGoForward:g,onnavigate:gs,onnavigatesuccess:gs,onnavigateerror:gs,oncurrententrychange:gs;\n" +
    "NavigationActivation;0;;;illegal;from:g,entry:g,navigationType:g;\n" +
    "NavigationCurrentEntryChangeEvent;2;Event;Event;args;navigationType:g,from:g;\n" +
    "NavigationDestination;0;;;illegal;getState:f0,url:g,key:g,id:g,index:g,sameDocument:g;\n" +
    "NavigationHistoryEntry;0;EventTarget;EventTarget;illegal;getState:f0,url:g,key:g,id:g,index:g,sameDocument:g,ondispose:gs;\n" +
    "NavigationPrecommitController;0;;;illegal;redirect:f1,addHandler:f1;\n" +
    "NavigationPreloadManager;0;;;illegal;enable:f0,disable:f0,setHeaderValue:f1,getState:f0;\n" +
    "NavigationTransition;0;;;illegal;navigationType:g,from:g,committed:g,finished:g;\n" +
    "OfflineAudioContext;1;BaseAudioContext;BaseAudioContext;count;startRendering:f0,length:g,oncomplete:gs;\n" +
    "PublicKeyCredential;0;Credential;Credential;illegal;getClientExtensionResults:f0,toJSON:f0,rawId:g,response:g,authenticatorAttachment:g;isConditionalMediationAvailable:f0,isUserVerifyingPlatformAuthenticatorAvailable:f0,getClientCapabilities:f0,parseCreationOptionsFromJSON:f1,parseRequestOptionsFromJSON:f1\n" +
    "ReadableByteStreamController;0;;;illegal;close:f0,enqueue:f1,error:f0,byobRequest:g,desiredSize:g;\n" +
    "ReadableStreamBYOBReader;1;;;args;read:f1,releaseLock:f0,cancel:f0,closed:g;\n" +
    "ReadableStreamBYOBRequest;0;;;illegal;respond:f1,respondWithNewView:f1,view:g;\n" +
    "Scheduler;0;;;illegal;postTask:f1,yield:f0;\n" +
    "TaskController;0;AbortController;AbortController;ok;setPriority:f1;\n" +
    "TaskPriorityChangeEvent;2;Event;Event;args;previousPriority:g;\n" +
    "TaskSignal;0;AbortSignal;AbortSignal;illegal;priority:g,onprioritychange:gs;any:f1\n" +
    "TransformStreamDefaultController;0;;;illegal;enqueue:f0,error:f0,terminate:f0,desiredSize:g;\n" +
    "VideoColorSpace;0;;;ok;toJSON:f0,primaries:g,transfer:g,matrix:g,fullRange:g;\n" +
    "VideoDecoder;1;EventTarget;EventTarget;args;configure:f1,decode:f1,flush:f0,reset:f0,close:f0,state:g,decodeQueueSize:g,ondequeue:gs;isConfigSupported:f1\n" +
    "VideoEncoder;1;EventTarget;EventTarget;args;configure:f1,encode:f1,flush:f0,reset:f0,close:f0,state:g,encodeQueueSize:g,ondequeue:gs;isConfigSupported:f1\n" +
    "VideoFrame;1;;;count;allocationSize:f0,copyTo:f1,clone:f0,close:f0,format:g,codedWidth:g,codedHeight:g,codedRect:g,visibleRect:g,displayWidth:g,displayHeight:g,duration:g,timestamp:g,colorSpace:g;\n" +
    "WebTransportBidirectionalStream;0;;;illegal;readable:g,writable:g;\n" +
    "WebTransportDatagramDuplexStream;0;;;illegal;readable:g,writable:g,maxDatagramSize:g,incomingMaxAge:gs,outgoingMaxAge:gs,incomingHighWaterMark:gs,outgoingHighWaterMark:gs;\n" +
    "WebTransportReceiveStream;0;ReadableStream;ReadableStream;illegal;getStats:f0;\n" +
    "WebTransportSendStream;0;WritableStream;WritableStream;illegal;getStats:f0,sendOrder:gs;\n";
  var TAG = typeof Symbol === 'function' ? Symbol.toStringTag : null;
  var hasOwn = Object.prototype.hasOwnProperty;

  function notOurs(what, iface) {
    return new TypeError("'" + what + "' called on an object that does " +
                         'not implement interface ' + iface + '.');
  }
  function unsupported(iface) {
    try {
      return new DOMException(iface + ' is not supported.',
                              'NotSupportedError');
    } catch (e) {
      return new TypeError(iface + ' is not supported.');
    }
  }
  function method(iface, name, len, isStatic) {
    var f;

    if (isStatic) {
      f = { [name]() {
        if (name === 'isTypeSupported' && iface === 'MediaRecorder') {
          return false;
        }
        if (name === 'isConfigSupported') {
          return Promise.resolve({ supported: false, config: arguments[0] });
        }
        if (name === 'getClientCapabilities') {
          return Promise.resolve({});
        }
        if (/^parse/.test(name)) {
          throw unsupported(iface);
        }
        return Promise.resolve(false);
      } }[name];
    } else {
      f = { [name]() { throw notOurs(name, iface); } }[name];
    }
    Object.defineProperty(f, 'length', { value: len, configurable: true });
    return f;
  }
  function accessor(iface, name, withSet) {
    var o = {
      get [name]() { throw notOurs('get ' + name, iface); },
      set [name](v) { throw notOurs('set ' + name, iface); }
    };
    var d = Object.getOwnPropertyDescriptor(o, name);

    return { get: d.get, set: withSet ? d.set : undefined,
             enumerable: true, configurable: true };
  }

  var ROWS = T.split('\n'), NAMES = new Set(ROWS.map(function (r) {
    return r.split(';')[0];
  }));
  /* a prototype parent from this table is built before its heirs (a
   * stable sort on one precomputed bit per row) */
  ROWS = ROWS.map(function (r) {
    return { r: r, k: NAMES.has(r.split(';')[3]) ? 1 : 0 };
  }).sort(function (x, y) {
    return x.k - y.k;
  }).map(function (x) {
    return x.r;
  });
  ROWS.forEach(function (row) {
    var f = row.split(';'), name = f[0], len = +f[1], parent = f[2];
    var protoParent = f[3], mode = f[4], C, P, base;

    if (!name || hasOwn.call(global, name) || global[name] !== undefined) {
      return;
    }
    C = { [name]: function () {
      if (mode === 'illegal') {
        throw new TypeError('Illegal constructor.');
      }
      if (!new.target) {
        throw new TypeError(name + " constructor: 'new' is required");
      }
      if (mode === 'args' && arguments.length < len) {
        throw new TypeError(name + ' constructor: At least ' + len +
                            ' argument' + (len > 1 ? 's' : '') +
                            ' required, but only ' + arguments.length +
                            ' passed');
      }
      if (mode === 'count' && arguments.length < len) {
        throw new TypeError(name + ' constructor: ' + arguments.length +
                            ' is not a valid argument count for any ' +
                            'overload.');
      }
      throw unsupported(name);
    } }[name];
    Object.defineProperty(C, 'length', { value: len, configurable: true });
    base = protoParent && global[protoParent] &&
           global[protoParent].prototype;
    P = Object.create(base || Object.prototype);
    f[5].split(',').forEach(function (m) {
      var kv = m.split(':');

      if (!kv[0]) {
        return;
      }
      if (kv[1].charAt(0) === 'f') {
        Object.defineProperty(P, kv[0], {
          value: method(name, kv[0], +kv[1].slice(1), false),
          writable: true, enumerable: true, configurable: true });
      } else {
        Object.defineProperty(P, kv[0], accessor(name, kv[0],
                                                 kv[1] === 'gs'));
      }
    });
    Object.defineProperty(P, 'constructor', { value: C, writable: true,
                                              configurable: true });
    if (TAG) {
      Object.defineProperty(P, TAG, { value: name, configurable: true });
    }
    /* the two iterable ones: an indexed list and a maplike */
    if (typeof Symbol === 'function' && (name === 'ImageTrackList' ||
                                         name === 'MediaKeyStatusMap')) {
      Object.defineProperty(P, Symbol.iterator, {
        value: name === 'ImageTrackList' ? Array.prototype.values : P.entries,
        writable: true, configurable: true });
    }
    Object.defineProperty(C, 'prototype', { value: P, writable: false,
                                            enumerable: false });
    f[6].split(',').forEach(function (m) {
      var kv = m.split(':');

      if (kv[0] && kv[1].charAt(0) === 'f') {
        Object.defineProperty(C, kv[0], {
          value: method(name, kv[0], +kv[1].slice(1), true),
          writable: true, enumerable: true, configurable: true });
      }
    });
    if (parent && typeof global[parent] === 'function') {
      try { Object.setPrototypeOf(C, global[parent]); } catch (e) { }
    }
    Object.defineProperty(global, name, { value: C, writable: true,
                                          configurable: true });
  });
}(this));
} catch (e) { }

/* ---- interface objects shaped like Firefox 153's ------------------------
 *
 * google.com/search's BotGuard picks a handful of interfaces at random each
 * run (SVGPatternElement, WritableStream, SpeechSynthesis, PopStateEvent...)
 * and reads them. Compared with the real Firefox 153 their constructors
 * differed in three ways any such check sees: Object.getPrototypeOf(C) was
 * Function.prototype instead of the parent interface (MouseEvent's is
 * UIEvent), .length was off (generics.js's Event wrappers said 2, and were
 * called "f"), and most prototypes carried an own toString() the generated
 * bindings give every interface, where only a stringifier has one.
 *
 * The table is Firefox's own, one entry per interface:
 * Name:length:ParentInterface:T (T when its prototype has an own toString),
 * dumped from the browser on the build host (2026-09-28). Applied only to
 * what exists here; ECMAScript's constructors are not in it. Location keeps
 * its toString whatever the table says: Firefox has it on the instance, and
 * '' + location must go on working.
 */
try {
(function (global) {
  var T = 'AbortController:0::;AbortSignal:0:EventTarget:;AbstractRange:0::;' +
    'AnalyserNode:1:AudioNode:;Animation:0:EventTarget:;' +
    'AnimationEffect:0::;AnimationEvent:1:Event:;' +
    'AnimationPlaybackEvent:1:Event:;AnimationTimeline:0::;Attr:0:Node:;' +
    'Audio:0::;AudioBuffer:1::;' +
    'AudioBufferSourceNode:1:AudioScheduledSourceNode:;' +
    'AudioContext:0:BaseAudioContext:;AudioData:1::;' +
    'AudioDecoder:1:EventTarget:;AudioDestinationNode:0:AudioNode:;' +
    'AudioEncoder:1:EventTarget:;AudioListener:0::;' +
    'AudioNode:0:EventTarget:;AudioParam:0::;AudioParamMap:0::;' +
    'AudioProcessingEvent:0:Event:;AudioScheduledSourceNode:0:AudioNode:;' +
    'AudioWorklet:0:Worklet:;AudioWorkletNode:2:AudioNode:;' +
    'AuthenticatorAssertionResponse:0:AuthenticatorResponse:;' +
    'AuthenticatorAttestationResponse:0:AuthenticatorResponse:;' +
    'AuthenticatorResponse:0::;BarProp:0::;BaseAudioContext:0:EventTarget:;' +
    'BeforeUnloadEvent:0:Event:;BiquadFilterNode:1:AudioNode:;Blob:0::;' +
    'BlobEvent:2:Event:;BroadcastChannel:1:EventTarget:;' +
    'ByteLengthQueuingStrategy:1::;CDATASection:0:Text:;' +
    'CSPViolationReportBody:0:ReportBody:;CSSAnimation:0:Animation:;' +
    'CSSConditionRule:0:CSSGroupingRule:;' +
    'CSSContainerRule:0:CSSConditionRule:;CSSCounterStyleRule:0:CSSRule:;' +
    'CSSFontFaceDescriptors:0:CSSStyleDeclaration:;' +
    'CSSFontFaceRule:0:CSSRule:;CSSFontFeatureValuesRule:0:CSSRule:;' +
    'CSSFontPaletteValuesRule:0:CSSRule:;CSSGroupingRule:0:CSSRule:;' +
    'CSSImportRule:0:CSSRule:;CSSKeyframeRule:0:CSSRule:;' +
    'CSSKeyframesRule:0:CSSRule:;CSSLayerBlockRule:0:CSSGroupingRule:;' +
    'CSSLayerStatementRule:0:CSSRule:;CSSMediaRule:0:CSSConditionRule:;' +
    'CSSMozDocumentRule:0:CSSConditionRule:;CSSNamespaceRule:0:CSSRule:;' +
    'CSSNestedDeclarations:0:CSSRule:;' +
    'CSSPageDescriptors:0:CSSStyleDeclaration:;' +
    'CSSPageRule:0:CSSGroupingRule:;' +
    'CSSPositionTryDescriptors:0:CSSStyleDeclaration:;' +
    'CSSPositionTryRule:0:CSSRule:;CSSPropertyRule:0:CSSRule:;CSSRule:0::;' +
    'CSSRuleList:0::;CSSScopeRule:0:CSSGroupingRule:;' +
    'CSSStartingStyleRule:0:CSSGroupingRule:;CSSStyleDeclaration:0::;' +
    'CSSStyleProperties:0:CSSStyleDeclaration:;' +
    'CSSStyleRule:0:CSSGroupingRule:;CSSStyleSheet:0:StyleSheet:;' +
    'CSSSupportsRule:0:CSSConditionRule:;CSSTransition:0:Animation:;' +
    'Cache:0::;CacheStorage:0::;CanvasCaptureMediaStream:0:MediaStream:;' +
    'CanvasGradient:0::;CanvasPattern:0::;CanvasRenderingContext2D:0::;' +
    'CaretPosition:0::;ChannelMergerNode:1:AudioNode:;' +
    'ChannelSplitterNode:1:AudioNode:;CharacterData:0:Node:;' +
    'Clipboard:0:EventTarget:;ClipboardEvent:1:Event:;ClipboardItem:1::;' +
    'CloseEvent:1:Event:;CloseWatcher:0:EventTarget:;CommandEvent:1:Event:;' +
    'Comment:0:CharacterData:;CompositionEvent:1:UIEvent:;' +
    'CompressionStream:1::;ConstantSourceNode:1:AudioScheduledSourceNode:;' +
    'ContentVisibilityAutoStateChangeEvent:1:Event:;' +
    'ConvolverNode:1:AudioNode:;CookieChangeEvent:1:Event:;' +
    'CookieStore:0:EventTarget:;CookieStoreManager:0::;' +
    'CountQueuingStrategy:1::;Credential:0::;CredentialsContainer:0::;' +
    'Crypto:0::;CryptoKey:0::;CustomElementRegistry:0::;' +
    'CustomEvent:1:Event:;CustomStateSet:0::;DOMException:0::;' +
    'DOMImplementation:0::;DOMMatrix:0:DOMMatrixReadOnly:;' +
    'DOMMatrixReadOnly:0::T;DOMParser:0::;DOMPoint:0:DOMPointReadOnly:;' +
    'DOMPointReadOnly:0::;DOMQuad:0::;DOMRect:0:DOMRectReadOnly:;' +
    'DOMRectList:0::;DOMRectReadOnly:0::;DOMStringList:0::;' +
    'DOMStringMap:0::;DOMTokenList:0::T;DataTransfer:0::;' +
    'DataTransferItem:0::;DataTransferItemList:0::;DecompressionStream:1::;' +
    'DelayNode:1:AudioNode:;DeviceMotionEvent:1:Event:;' +
    'DeviceOrientationEvent:1:Event:;Directory:0::;Document:0:Node:;' +
    'DocumentFragment:0:Node:;DocumentPictureInPicture:0:EventTarget:;' +
    'DocumentPictureInPictureEvent:2:Event:;' +
    'DocumentTimeline:0:AnimationTimeline:;DocumentType:0:Node:;' +
    'DragEvent:1:MouseEvent:;DynamicsCompressorNode:1:AudioNode:;' +
    'Element:0:Node:;ElementInternals:0::;EncodedAudioChunk:1::;' +
    'EncodedVideoChunk:1::;ErrorEvent:1:Event:;Event:1::;EventCounts:0::;' +
    'EventSource:1:EventTarget:;EventTarget:0::;File:2:Blob:;FileList:0::;' +
    'FileReader:0:EventTarget:;FileSystem:0::;' +
    'FileSystemDirectoryEntry:0:FileSystemEntry:;' +
    'FileSystemDirectoryHandle:0:FileSystemHandle:;' +
    'FileSystemDirectoryReader:0::;FileSystemEntry:0::;' +
    'FileSystemFileEntry:0:FileSystemEntry:;' +
    'FileSystemFileHandle:0:FileSystemHandle:;FileSystemHandle:0::;' +
    'FileSystemWritableFileStream:0:WritableStream:;FocusEvent:1:UIEvent:;' +
    'FontFace:2::;FontFaceSet:0:EventTarget:;FontFaceSetLoadEvent:1:Event:;' +
    'FormData:0::;FormDataEvent:1:Event:;FragmentDirective:0::;GPU:0::;' +
    'GPUAdapter:0::;GPUAdapterInfo:0::;GPUBindGroup:0::;' +
    'GPUBindGroupLayout:0::;GPUBuffer:0::;GPUCanvasContext:0::;' +
    'GPUCommandBuffer:0::;GPUCommandEncoder:0::;GPUCompilationInfo:0::;' +
    'GPUCompilationMessage:0::;GPUComputePassEncoder:0::;' +
    'GPUComputePipeline:0::;GPUDevice:0:EventTarget:;GPUDeviceLostInfo:0::;' +
    'GPUError:0::;GPUExternalTexture:0::;GPUInternalError:1:GPUError:;' +
    'GPUOutOfMemoryError:1:GPUError:;GPUPipelineError:2:DOMException:;' +
    'GPUPipelineLayout:0::;GPUQuerySet:0::;GPUQueue:0::;' +
    'GPURenderBundle:0::;GPURenderBundleEncoder:0::;' +
    'GPURenderPassEncoder:0::;GPURenderPipeline:0::;GPUSampler:0::;' +
    'GPUShaderModule:0::;GPUSupportedFeatures:0::;GPUSupportedLimits:0::;' +
    'GPUTexture:0::;GPUTextureView:0::;GPUUncapturedErrorEvent:2:Event:;' +
    'GPUValidationError:1:GPUError:;GainNode:1:AudioNode:;Gamepad:0::;' +
    'GamepadButton:0::;GamepadEvent:1:Event:;GamepadHapticActuator:0::;' +
    'GamepadPose:0::;Geolocation:0::;GeolocationCoordinates:0::;' +
    'GeolocationPosition:0::;GeolocationPositionError:0::;' +
    'HTMLAllCollection:0::;HTMLAnchorElement:0:HTMLElement:T;' +
    'HTMLAreaElement:0:HTMLElement:T;HTMLAudioElement:0:HTMLMediaElement:;' +
    'HTMLBRElement:0:HTMLElement:;HTMLBaseElement:0:HTMLElement:;' +
    'HTMLBodyElement:0:HTMLElement:;HTMLButtonElement:0:HTMLElement:;' +
    'HTMLCanvasElement:0:HTMLElement:;HTMLCollection:0::;' +
    'HTMLDListElement:0:HTMLElement:;HTMLDataElement:0:HTMLElement:;' +
    'HTMLDataListElement:0:HTMLElement:;HTMLDetailsElement:0:HTMLElement:;' +
    'HTMLDialogElement:0:HTMLElement:;HTMLDirectoryElement:0:HTMLElement:;' +
    'HTMLDivElement:0:HTMLElement:;HTMLDocument:0:Document:;' +
    'HTMLElement:0:Element:;HTMLEmbedElement:0:HTMLElement:;' +
    'HTMLFieldSetElement:0:HTMLElement:;HTMLFontElement:0:HTMLElement:;' +
    'HTMLFormControlsCollection:0:HTMLCollection:;' +
    'HTMLFormElement:0:HTMLElement:;HTMLFrameElement:0:HTMLElement:;' +
    'HTMLFrameSetElement:0:HTMLElement:;HTMLHRElement:0:HTMLElement:;' +
    'HTMLHeadElement:0:HTMLElement:;HTMLHeadingElement:0:HTMLElement:;' +
    'HTMLHtmlElement:0:HTMLElement:;HTMLIFrameElement:0:HTMLElement:;' +
    'HTMLImageElement:0:HTMLElement:;HTMLInputElement:0:HTMLElement:;' +
    'HTMLLIElement:0:HTMLElement:;HTMLLabelElement:0:HTMLElement:;' +
    'HTMLLegendElement:0:HTMLElement:;HTMLLinkElement:0:HTMLElement:;' +
    'HTMLMapElement:0:HTMLElement:;HTMLMarqueeElement:0:HTMLElement:;' +
    'HTMLMediaElement:0:HTMLElement:;HTMLMenuElement:0:HTMLElement:;' +
    'HTMLMetaElement:0:HTMLElement:;HTMLMeterElement:0:HTMLElement:;' +
    'HTMLModElement:0:HTMLElement:;HTMLOListElement:0:HTMLElement:;' +
    'HTMLObjectElement:0:HTMLElement:;HTMLOptGroupElement:0:HTMLElement:;' +
    'HTMLOptionElement:0:HTMLElement:;' +
    'HTMLOptionsCollection:0:HTMLCollection:;' +
    'HTMLOutputElement:0:HTMLElement:;HTMLParagraphElement:0:HTMLElement:;' +
    'HTMLParamElement:0:HTMLElement:;HTMLPictureElement:0:HTMLElement:;' +
    'HTMLPreElement:0:HTMLElement:;HTMLProgressElement:0:HTMLElement:;' +
    'HTMLQuoteElement:0:HTMLElement:;HTMLScriptElement:0:HTMLElement:;' +
    'HTMLSelectElement:0:HTMLElement:;HTMLSlotElement:0:HTMLElement:;' +
    'HTMLSourceElement:0:HTMLElement:;HTMLSpanElement:0:HTMLElement:;' +
    'HTMLStyleElement:0:HTMLElement:;' +
    'HTMLTableCaptionElement:0:HTMLElement:;' +
    'HTMLTableCellElement:0:HTMLElement:;' +
    'HTMLTableColElement:0:HTMLElement:;HTMLTableElement:0:HTMLElement:;' +
    'HTMLTableRowElement:0:HTMLElement:;' +
    'HTMLTableSectionElement:0:HTMLElement:;' +
    'HTMLTemplateElement:0:HTMLElement:;HTMLTextAreaElement:0:HTMLElement:;' +
    'HTMLTimeElement:0:HTMLElement:;HTMLTitleElement:0:HTMLElement:;' +
    'HTMLTrackElement:0:HTMLElement:;HTMLUListElement:0:HTMLElement:;' +
    'HTMLUnknownElement:0:HTMLElement:;' +
    'HTMLVideoElement:0:HTMLMediaElement:;HashChangeEvent:1:Event:;' +
    'Headers:0::;Highlight:0::;HighlightRegistry:0::;History:0::;' +
    'IDBCursor:0::;IDBCursorWithValue:0:IDBCursor:;' +
    'IDBDatabase:0:EventTarget:;IDBFactory:0::;IDBIndex:0::;' +
    'IDBKeyRange:0::;IDBObjectStore:0::;IDBOpenDBRequest:0:IDBRequest:;' +
    'IDBRecord:0::;IDBRequest:0:EventTarget:;IDBTransaction:0:EventTarget:;' +
    'IDBVersionChangeEvent:1:Event:;IIRFilterNode:2:AudioNode:;' +
    'IdleDeadline:0::;Image:0::;ImageBitmap:0::;' +
    'ImageBitmapRenderingContext:0::;ImageData:2::;ImageDecoder:1::;' +
    'ImageTrack:0::;ImageTrackList:0::;InputEvent:1:UIEvent:;' +
    'IntegrityViolationReportBody:0:ReportBody:;IntersectionObserver:1::;' +
    'IntersectionObserverEntry:0::;KeyboardEvent:1:UIEvent:;' +
    'KeyframeEffect:1:AnimationEffect:;' +
    'LargestContentfulPaint:0:PerformanceEntry:;Location:0::;Lock:0::;' +
    'LockManager:0::;MIDIAccess:0:EventTarget:;' +
    'MIDIConnectionEvent:1:Event:;MIDIInput:0:MIDIPort:;MIDIInputMap:0::;' +
    'MIDIMessageEvent:1:Event:;MIDIOutput:0:MIDIPort:;MIDIOutputMap:0::;' +
    'MIDIPort:0:EventTarget:;MathMLElement:0:Element:;' +
    'MediaCapabilities:0::;MediaDeviceInfo:0::;MediaDevices:0:EventTarget:;' +
    'MediaElementAudioSourceNode:2:AudioNode:;MediaEncryptedEvent:1:Event:;' +
    'MediaError:0::;MediaKeyError:0:Event:;MediaKeyMessageEvent:2:Event:;' +
    'MediaKeySession:0:EventTarget:;MediaKeyStatusMap:0::;' +
    'MediaKeySystemAccess:0::;MediaKeys:0::;MediaList:0::T;' +
    'MediaMetadata:0::;MediaQueryList:0:EventTarget:;' +
    'MediaQueryListEvent:1:Event:;MediaRecorder:1:EventTarget:;' +
    'MediaRecorderErrorEvent:2:Event:;MediaSession:0::;' +
    'MediaSource:0:EventTarget:;MediaStream:0:EventTarget:;' +
    'MediaStreamAudioDestinationNode:1:AudioNode:;' +
    'MediaStreamAudioSourceNode:2:AudioNode:;MediaStreamEvent:1:Event:;' +
    'MediaStreamTrack:0:EventTarget:;' +
    'MediaStreamTrackAudioSourceNode:2:AudioNode:;' +
    'MediaStreamTrackEvent:2:Event:;MessageChannel:0::;' +
    'MessageEvent:1:Event:;MessagePort:0:EventTarget:;MimeType:0::;' +
    'MimeTypeArray:0::;MouseEvent:1:UIEvent:;' +
    'MouseScrollEvent:0:MouseEvent:;MutationObserver:1::;' +
    'MutationRecord:0::;NamedNodeMap:0::;NavigateEvent:2:Event:;' +
    'Navigation:0:EventTarget:;NavigationActivation:0::;' +
    'NavigationCurrentEntryChangeEvent:2:Event:;NavigationDestination:0::;' +
    'NavigationHistoryEntry:0:EventTarget:;' +
    'NavigationPrecommitController:0::;NavigationPreloadManager:0::;' +
    'NavigationTransition:0::;Navigator:0::;NavigatorLogin:0::;' +
    'Node:0:EventTarget:;NodeIterator:0::;NodeList:0::;' +
    'Notification:1:EventTarget:;OfflineAudioCompletionEvent:2:Event:;' +
    'OfflineAudioContext:1:BaseAudioContext:;' +
    'OffscreenCanvas:2:EventTarget:;OffscreenCanvasRenderingContext2D:0::;' +
    'Option:0::;OscillatorNode:1:AudioScheduledSourceNode:;' +
    'PageTransitionEvent:1:Event:;PaintRequest:0::;PaintRequestList:0::;' +
    'PannerNode:1:AudioNode:;Path2D:0::;Performance:0:EventTarget:;' +
    'PerformanceEntry:0::;PerformanceEventTiming:0:PerformanceEntry:;' +
    'PerformanceMark:1:PerformanceEntry:;' +
    'PerformanceMeasure:0:PerformanceEntry:;PerformanceNavigation:0::;' +
    'PerformanceNavigationTiming:0:PerformanceResourceTiming:;' +
    'PerformanceObserver:1::;PerformanceObserverEntryList:0::;' +
    'PerformancePaintTiming:0:PerformanceEntry:;' +
    'PerformanceResourceTiming:0:PerformanceEntry:;' +
    'PerformanceServerTiming:0::;PerformanceTiming:0::;PeriodicWave:1::;' +
    'PermissionStatus:0:EventTarget:;Permissions:0::;' +
    'PictureInPictureEvent:2:Event:;PictureInPictureWindow:0:EventTarget:;' +
    'Plugin:0::;PluginArray:0::;PointerEvent:1:MouseEvent:;' +
    'PopStateEvent:1:Event:;PopupBlockedEvent:1:Event:;' +
    'ProcessingInstruction:0:CharacterData:;ProgressEvent:1:Event:;' +
    'PromiseRejectionEvent:2:Event:;PublicKeyCredential:0:Credential:;' +
    'PushManager:0::;PushSubscription:0::;PushSubscriptionOptions:0::;' +
    'RTCCertificate:0::;RTCDTMFSender:0:EventTarget:;' +
    'RTCDTMFToneChangeEvent:1:Event:;RTCDataChannel:0:EventTarget:;' +
    'RTCDataChannelEvent:2:Event:;RTCDtlsTransport:0:EventTarget:;' +
    'RTCEncodedAudioFrame:1::;RTCEncodedVideoFrame:1::;' +
    'RTCError:1:DOMException:;RTCErrorEvent:2:Event:;RTCIceCandidate:0::;' +
    'RTCIceTransport:0:EventTarget:;RTCPeerConnection:0:EventTarget:;' +
    'RTCPeerConnectionIceErrorEvent:2:Event:;' +
    'RTCPeerConnectionIceEvent:1:Event:;RTCRtpReceiver:0::;' +
    'RTCRtpScriptTransform:1::;RTCRtpSender:0::;RTCRtpTransceiver:0::;' +
    'RTCSctpTransport:0:EventTarget:;RTCSessionDescription:1::;' +
    'RTCStatsReport:0::;RTCTrackEvent:2:Event:;RadioNodeList:0:NodeList:;' +
    'Range:0:AbstractRange:T;ReadableByteStreamController:0::;' +
    'ReadableStream:0::;ReadableStreamBYOBReader:1::;' +
    'ReadableStreamBYOBRequest:0::;ReadableStreamDefaultController:0::;' +
    'ReadableStreamDefaultReader:1::;ReportBody:0::;ReportingObserver:1::;' +
    'Request:1::;ResizeObserver:1::;ResizeObserverEntry:0::;' +
    'ResizeObserverSize:0::;Response:0::;SVGAElement:0:SVGGraphicsElement:;' +
    'SVGAngle:0::;SVGAnimateElement:0:SVGAnimationElement:;' +
    'SVGAnimateMotionElement:0:SVGAnimationElement:;' +
    'SVGAnimateTransformElement:0:SVGAnimationElement:;' +
    'SVGAnimatedAngle:0::;SVGAnimatedBoolean:0::;' +
    'SVGAnimatedEnumeration:0::;SVGAnimatedInteger:0::;' +
    'SVGAnimatedLength:0::;SVGAnimatedLengthList:0::;SVGAnimatedNumber:0::;' +
    'SVGAnimatedNumberList:0::;SVGAnimatedPreserveAspectRatio:0::;' +
    'SVGAnimatedRect:0::;SVGAnimatedString:0::;' +
    'SVGAnimatedTransformList:0::;SVGAnimationElement:0:SVGElement:;' +
    'SVGCircleElement:0:SVGGeometryElement:;' +
    'SVGClipPathElement:0:SVGElement:;' +
    'SVGComponentTransferFunctionElement:0:SVGElement:;' +
    'SVGDefsElement:0:SVGGraphicsElement:;SVGDescElement:0:SVGElement:;' +
    'SVGElement:0:Element:;SVGEllipseElement:0:SVGGeometryElement:;' +
    'SVGFEBlendElement:0:SVGElement:;SVGFEColorMatrixElement:0:SVGElement:;' +
    'SVGFEComponentTransferElement:0:SVGElement:;' +
    'SVGFECompositeElement:0:SVGElement:;' +
    'SVGFEConvolveMatrixElement:0:SVGElement:;' +
    'SVGFEDiffuseLightingElement:0:SVGElement:;' +
    'SVGFEDisplacementMapElement:0:SVGElement:;' +
    'SVGFEDistantLightElement:0:SVGElement:;' +
    'SVGFEDropShadowElement:0:SVGElement:;SVGFEFloodElement:0:SVGElement:;' +
    'SVGFEFuncAElement:0:SVGComponentTransferFunctionElement:;' +
    'SVGFEFuncBElement:0:SVGComponentTransferFunctionElement:;' +
    'SVGFEFuncGElement:0:SVGComponentTransferFunctionElement:;' +
    'SVGFEFuncRElement:0:SVGComponentTransferFunctionElement:;' +
    'SVGFEGaussianBlurElement:0:SVGElement:;' +
    'SVGFEImageElement:0:SVGElement:;SVGFEMergeElement:0:SVGElement:;' +
    'SVGFEMergeNodeElement:0:SVGElement:;' +
    'SVGFEMorphologyElement:0:SVGElement:;SVGFEOffsetElement:0:SVGElement:;' +
    'SVGFEPointLightElement:0:SVGElement:;' +
    'SVGFESpecularLightingElement:0:SVGElement:;' +
    'SVGFESpotLightElement:0:SVGElement:;SVGFETileElement:0:SVGElement:;' +
    'SVGFETurbulenceElement:0:SVGElement:;SVGFilterElement:0:SVGElement:;' +
    'SVGForeignObjectElement:0:SVGGraphicsElement:;' +
    'SVGGElement:0:SVGGraphicsElement:;' +
    'SVGGeometryElement:0:SVGGraphicsElement:;' +
    'SVGGradientElement:0:SVGElement:;SVGGraphicsElement:0:SVGElement:;' +
    'SVGImageElement:0:SVGGraphicsElement:;SVGLength:0::;SVGLengthList:0::;' +
    'SVGLineElement:0:SVGGeometryElement:;' +
    'SVGLinearGradientElement:0:SVGGradientElement:;' +
    'SVGMPathElement:0:SVGElement:;SVGMarkerElement:0:SVGElement:;' +
    'SVGMaskElement:0:SVGElement:;SVGMatrix:0::;' +
    'SVGMetadataElement:0:SVGElement:;SVGNumber:0::;SVGNumberList:0::;' +
    'SVGPathElement:0:SVGGeometryElement:;SVGPatternElement:0:SVGElement:;' +
    'SVGPoint:0::;SVGPointList:0::;SVGPolygonElement:0:SVGGeometryElement:;' +
    'SVGPolylineElement:0:SVGGeometryElement:;SVGPreserveAspectRatio:0::;' +
    'SVGRadialGradientElement:0:SVGGradientElement:;SVGRect:0::;' +
    'SVGRectElement:0:SVGGeometryElement:;' +
    'SVGSVGElement:0:SVGGraphicsElement:;SVGScriptElement:0:SVGElement:;' +
    'SVGSetElement:0:SVGAnimationElement:;SVGStopElement:0:SVGElement:;' +
    'SVGStringList:0::;SVGStyleElement:0:SVGElement:;' +
    'SVGSwitchElement:0:SVGGraphicsElement:;' +
    'SVGSymbolElement:0:SVGGraphicsElement:;' +
    'SVGTSpanElement:0:SVGTextPositioningElement:;' +
    'SVGTextContentElement:0:SVGGraphicsElement:;' +
    'SVGTextElement:0:SVGTextPositioningElement:;' +
    'SVGTextPathElement:0:SVGTextContentElement:;' +
    'SVGTextPositioningElement:0:SVGTextContentElement:;' +
    'SVGTitleElement:0:SVGElement:;SVGTransform:0::;SVGTransformList:0::;' +
    'SVGUseElement:0:SVGGraphicsElement:;SVGViewElement:0:SVGElement:;' +
    'Sanitizer:0::;Scheduler:0::;Screen:0:EventTarget:;' +
    'ScreenOrientation:0:EventTarget:;ScriptProcessorNode:0:AudioNode:;' +
    'ScrollAreaEvent:0:UIEvent:;SecurityPolicyViolationEvent:1:Event:;' +
    'Selection:0::T;Serial:0:EventTarget:;SerialPort:0:EventTarget:;' +
    'ServiceWorker:0:EventTarget:;ServiceWorkerContainer:0:EventTarget:;' +
    'ServiceWorkerRegistration:0:EventTarget:;' +
    'ShadowRoot:0:DocumentFragment:;SharedWorker:1:EventTarget:;' +
    'SourceBuffer:0:EventTarget:;SourceBufferList:0:EventTarget:;' +
    'SpeechSynthesis:0:EventTarget:;' +
    'SpeechSynthesisErrorEvent:2:SpeechSynthesisEvent:;' +
    'SpeechSynthesisEvent:2:Event:;SpeechSynthesisUtterance:0:EventTarget:;' +
    'SpeechSynthesisVoice:0::;StaticRange:1:AbstractRange:;' +
    'StereoPannerNode:1:AudioNode:;Storage:0::;StorageEvent:1:Event:;' +
    'StorageManager:0::;StyleSheet:0::;StyleSheetList:0::;' +
    'SubmitEvent:1:Event:;SubtleCrypto:0::;' +
    'TaskController:0:AbortController:;TaskPriorityChangeEvent:2:Event:;' +
    'TaskSignal:0:AbortSignal:;Text:0:CharacterData:;TextDecoder:0::;' +
    'TextDecoderStream:0::;TextEncoder:0::;TextEncoderStream:0::;' +
    'TextEvent:0:UIEvent:;TextMetrics:0::;TextTrack:0:EventTarget:;' +
    'TextTrackCue:0:EventTarget:;TextTrackCueList:0::;' +
    'TextTrackList:0:EventTarget:;TimeEvent:0:Event:;TimeRanges:0::;' +
    'ToggleEvent:1:Event:;TrackEvent:1:Event:;TransformStream:0::;' +
    'TransformStreamDefaultController:0::;TransitionEvent:1:Event:;' +
    'TreeWalker:0::;TrustedHTML:0::T;TrustedScript:0::T;' +
    'TrustedScriptURL:0::T;TrustedTypePolicy:0::;' +
    'TrustedTypePolicyFactory:0::;UIEvent:1:Event:;URL:1::T;URLPattern:0::;' +
    'URLSearchParams:0::T;UserActivation:0::;VTTCue:3:TextTrackCue:;' +
    'VTTRegion:0::;ValidityState:0::;VideoColorSpace:0::;' +
    'VideoDecoder:1:EventTarget:;VideoEncoder:1:EventTarget:;' +
    'VideoFrame:1::;VideoPlaybackQuality:0::;ViewTransition:0::;' +
    'ViewTransitionTypeSet:0::;VisualViewport:0:EventTarget:;' +
    'WGSLLanguageFeatures:0::;WakeLock:0::;WakeLockSentinel:0:EventTarget:;' +
    'WaveShaperNode:1:AudioNode:;WebGL2RenderingContext:0::;' +
    'WebGLActiveInfo:0::;WebGLBuffer:0::;WebGLContextEvent:1:Event:;' +
    'WebGLFramebuffer:0::;WebGLProgram:0::;WebGLQuery:0::;' +
    'WebGLRenderbuffer:0::;WebGLRenderingContext:0::;WebGLSampler:0::;' +
    'WebGLShader:0::;WebGLShaderPrecisionFormat:0::;WebGLSync:0::;' +
    'WebGLTexture:0::;WebGLTransformFeedback:0::;WebGLUniformLocation:0::;' +
    'WebGLVertexArrayObject:0::;WebKitCSSMatrix:0:DOMMatrixReadOnly:;' +
    'WebSocket:1:EventTarget:;WebTransport:1::;' +
    'WebTransportBidirectionalStream:0::;' +
    'WebTransportDatagramDuplexStream:0::;' +
    'WebTransportError:0:DOMException:;' +
    'WebTransportReceiveStream:0:ReadableStream:;' +
    'WebTransportSendStream:0:WritableStream:;WheelEvent:1:MouseEvent:;' +
    'Window:0:EventTarget:;Worker:1:EventTarget:;Worklet:0::;' +
    'WritableStream:0::;WritableStreamDefaultController:0::;' +
    'WritableStreamDefaultWriter:1::;XMLDocument:0:Document:;' +
    'XMLHttpRequest:0:XMLHttpRequestEventTarget:;' +
    'XMLHttpRequestEventTarget:0:EventTarget:;' +
    'XMLHttpRequestUpload:0:XMLHttpRequestEventTarget:;XMLSerializer:0::;' +
    'XPathEvaluator:0::;XPathExpression:0::;XPathResult:0::;' +
    'XSLTProcessor:0::;';
  var hasOwn = function (o, k) {
    try { return Object.prototype.hasOwnProperty.call(o, k); }
    catch (e) { return false; }
  };
  var rows = T.split(';');
  var i, f, C, P, want;
  /* An alias (WebKitCSSMatrix is DOMMatrix, in Firefox too) is one
   * function under two names; it keeps the name it has rather than
   * taking whichever row comes last. */
  var known = {};
  for (i = 0; i < rows.length; i++) {
    known[rows[i].split(':')[0]] = true;
  }

  for (i = 0; i < rows.length; i++) {
    if (!rows[i]) {
      continue;
    }
    f = rows[i].split(':');
    try { C = global[f[0]]; } catch (e) { continue; }
    if (typeof C !== 'function') {
      continue;
    }
    want = +f[1];
    try {
      if (C.length !== want) {
        Object.defineProperty(C, 'length', { value: want,
                                             configurable: true });
      }
      if (C.name !== f[0] && !known[C.name]) {
        Object.defineProperty(C, 'name', { value: f[0],
                                           configurable: true });
      }
    } catch (e) { }
    if (f[2]) {
      P = global[f[2]];
      if (typeof P === 'function' && P !== C) {
        try {
          if (Object.getPrototypeOf(C) !== P) {
            Object.setPrototypeOf(C, P);
          }
        } catch (e) { }
      }
    }
    if (!f[3] && f[0] !== 'Location' && C.prototype &&
        hasOwn(C.prototype, 'toString')) {
      try { delete C.prototype.toString; } catch (e) { }
    }
  }
}(this));
} catch (e) { }

/* ---- CSSStyleProperties, as Firefox 153 builds a style ---------------------
 *
 * Firefox 153 has the property members of a style declaration on
 * CSSStyleProperties.prototype and only the nine CSSOM members on
 * CSSStyleDeclaration.prototype under it; `element.style` reads "[object
 * CSSStyleProperties]". Here one prototype had both, plus the IE-era
 * getAttribute/setAttribute/removeAttribute, the long-dead
 * setPropertyValue/setPropertyPriority and the IDL's dashed_attribute
 * placeholder, none of which Firefox has. google.com/search's BotGuard evals
 * `document.createElement('div').style` and reads it.
 *
 * The binding hands every declaration the one prototype it knows, so that
 * object becomes CSSStyleProperties.prototype and a new object under it takes
 * the CSSOM members and the CSSStyleDeclaration name.
 */
try {
(function (global) {
  var TAG = typeof Symbol === 'function' ? Symbol.toStringTag : null;
  var hasOwn = Object.prototype.hasOwnProperty;
  var CSD = global.CSSStyleDeclaration, SP, core, CSP, i, d;
  var CORE = ['cssText', 'length', 'parentRule', 'getPropertyValue',
              'getPropertyPriority', 'setProperty', 'removeProperty', 'item'];
  var JUNK = ['getAttribute', 'setAttribute', 'removeAttribute',
              'dashed_attribute', 'setPropertyValue', 'setPropertyPriority'];

  if (typeof CSD !== 'function' || !CSD.prototype) {
    return;
  }
  /* Already done (the second run). */
  if (typeof global.CSSStyleProperties === 'function' &&
      global.CSSStyleProperties.prototype &&
      Object.getPrototypeOf(global.CSSStyleProperties.prototype) ===
      CSD.prototype) {
    return;
  }
  try {
    var st = global.document.createElement('div').style;
    SP = Object.getPrototypeOf(st);
  } catch (e) {
    return;
  }
  if (SP !== CSD.prototype) {
    return;
  }

  core = Object.create(Object.getPrototypeOf(SP));
  try {
    Object.defineProperty(CSD, 'prototype', { value: core });
  } catch (e) {
    return;          /* not writable here: leave the old shape whole */
  }
  for (i = 0; i < CORE.length; i++) {
    d = Object.getOwnPropertyDescriptor(SP, CORE[i]);
    if (d) {
      try {
        Object.defineProperty(core, CORE[i], d);
        delete SP[CORE[i]];
      } catch (e) { }
    }
  }
  if (typeof Symbol === 'function' && hasOwn.call(SP, Symbol.iterator)) {
    try {
      Object.defineProperty(core, Symbol.iterator,
        Object.getOwnPropertyDescriptor(SP, Symbol.iterator));
      delete SP[Symbol.iterator];
    } catch (e) { }
  }
  for (i = 0; i < JUNK.length; i++) {
    if (hasOwn.call(SP, JUNK[i])) {
      try { delete SP[JUNK[i]]; } catch (e) { }
    }
  }
  Object.setPrototypeOf(SP, core);
  CSP = { CSSStyleProperties: function () {
    throw new TypeError('Illegal constructor.');
  } }.CSSStyleProperties;
  try {
    Object.defineProperty(core, 'constructor',
      { value: CSD, writable: true, configurable: true });
    Object.defineProperty(SP, 'constructor',
      { value: CSP, writable: true, configurable: true });
    Object.defineProperty(CSP, 'prototype', { value: SP, writable: false });
    Object.setPrototypeOf(CSP, CSD);
    if (TAG) {
      Object.defineProperty(core, TAG,
        { value: 'CSSStyleDeclaration', configurable: true });
      Object.defineProperty(SP, TAG,
        { value: 'CSSStyleProperties', configurable: true });
    }
    Object.defineProperty(global, 'CSSStyleProperties',
      { value: CSP, writable: true, configurable: true });
  } catch (e) { }
}(this));
} catch (e) { }


/* ---- Trusted Types -----------------------------------------------------------
 *
 * Firefox 153 has them, so window.trustedTypes exists there -- and
 * google.com/search's BotGuard reads it, while its own loader builds a policy
 * with trustedTypes.createPolicy() whenever the object is present. No policy
 * is ever enforced here (there is no CSP for them to enforce), which is the
 * browser behaviour for a page that sets no require-trusted-types-for: the
 * sinks take a TrustedHTML or a string alike, through ToString. The one sink
 * that cannot work through ToString is eval(), which returns a non-string
 * argument unchanged; quickjs.c treats an object carrying the script text
 * under \x01\x01NSK_ttScript as code-like, as Firefox does a TrustedScript.
 */
try {
(function (global) {
  var TAG = typeof Symbol === 'function' ? Symbol.toStringTag : null;
  var TEXT = '\x01\x01NSK_tt';
  var SCRIPT = '\x01\x01NSK_ttScript';
  var hasOwn = Object.prototype.hasOwnProperty;

  if (hasOwn.call(global, 'trustedTypes') ||
      typeof global.TrustedHTML === 'function') {
    return;
  }

  function iface(name) {
    var f = { [name]: function () {
      throw new TypeError('Illegal constructor.');
    } }[name];
    if (TAG) {
      Object.defineProperty(f.prototype, TAG,
        { value: name, configurable: true });
    }
    Object.defineProperty(global, name,
      { value: f, writable: true, configurable: true });
    return f;
  }
  function hide(o, k, v) {
    Object.defineProperty(o, k, { value: v, enumerable: false,
                                  writable: false, configurable: false });
  }
  function brand(C, name) {
    var toStr = { toString() {
      if (this === null || typeof this !== 'object' || !hasOwn.call(this, TEXT) ||
          Object.getPrototypeOf(this) !== C.prototype) {
        throw new TypeError("'toString' called on an object that does not " +
                            'implement interface ' + name + '.');
      }
      return this[TEXT];
    } }.toString;
    var toJSON = { toJSON() { return toStr.call(this); } }.toJSON;
    Object.defineProperty(C.prototype, 'toString',
      { value: toStr, writable: true, enumerable: true, configurable: true });
    Object.defineProperty(C.prototype, 'toJSON',
      { value: toJSON, writable: true, enumerable: true, configurable: true });
  }

  var HTML = iface('TrustedHTML'), Script = iface('TrustedScript');
  var URLc = iface('TrustedScriptURL');
  var Policy = iface('TrustedTypePolicy');
  var Factory = iface('TrustedTypePolicyFactory');
  brand(HTML, 'TrustedHTML');
  brand(Script, 'TrustedScript');
  brand(URLc, 'TrustedScriptURL');

  function make(C, s) {
    var o = Object.create(C.prototype);
    hide(o, TEXT, s);
    if (C === Script) {
      hide(o, SCRIPT, s);
    }
    return o;
  }

  var policies = [], defaultPolicy = null;
  var KINDS = [['createHTML', HTML], ['createScript', Script],
               ['createScriptURL', URLc]];

  KINDS.forEach(function (k) {
    var m = { [k[0]](input) {
      var rules = this && this[TEXT], args, v;

      if (!rules) {
        throw new TypeError("'" + k[0] + "' called on an object that " +
                            'does not implement interface TrustedTypePolicy.');
      }
      if (typeof rules.o[k[0]] !== 'function') {
        throw new TypeError("Policy " + rules.name + "'s " +
                            "TrustedTypePolicyOptions did not specify a '" +
                            k[0] + "' member.");
      }
      args = Array.prototype.slice.call(arguments, 1);
      v = rules.o[k[0]].apply(undefined, [String(input)].concat(args));
      return make(k[1], v === null || v === undefined ? '' : String(v));
    } }[k[0]];
    Object.defineProperty(Policy.prototype, k[0],
      { value: m, writable: true, enumerable: true, configurable: true });
  });
  Object.defineProperty(Policy.prototype, 'name', {
    get: Object.getOwnPropertyDescriptor({ get name() {
      return this[TEXT] ? this[TEXT].name : undefined;
    } }, 'name').get, enumerable: true, configurable: true });

  var methods = {
    createPolicy(name, options) {
      var p, o = {};

      if (arguments.length < 1) {
        throw new TypeError('TrustedTypePolicyFactory.createPolicy: At ' +
                            'least 1 argument required, but only 0 passed');
      }
      name = String(name);
      if (options !== undefined && options !== null) {
        if (typeof options !== 'object' && typeof options !== 'function') {
          throw new TypeError("TrustedTypePolicyFactory.createPolicy: " +
                              "Argument 2 can't be converted to a " +
                              'dictionary.');
        }
        o.createHTML = options.createHTML;
        o.createScript = options.createScript;
        o.createScriptURL = options.createScriptURL;
      }
      if (name === 'default' && defaultPolicy !== null) {
        throw new TypeError('Policy with name "default" already exists.');
      }
      p = Object.create(Policy.prototype);
      hide(p, TEXT, { name: name, o: o });
      policies.push(p);
      if (name === 'default') {
        defaultPolicy = p;
      }
      return p;
    },
    isHTML(v) { return isBrand(v, HTML); },
    isScript(v) { return isBrand(v, Script); },
    isScriptURL(v) { return isBrand(v, URLc); },
    getAttributeType(tagName, attribute, elementNs, attrNs) {
      var t = String(tagName).toLowerCase(), a = String(attribute).toLowerCase();

      if ((attrNs === undefined || attrNs === null || attrNs === '') &&
          /^on/.test(a)) {
        return 'TrustedScript';
      }
      if (t === 'iframe' && a === 'srcdoc') { return 'TrustedHTML'; }
      if (t === 'script' && a === 'src') { return 'TrustedScriptURL'; }
      return null;
    },
    getPropertyType(tagName, property) {
      var t = String(tagName).toLowerCase(), p = String(property);

      if (p === 'innerHTML' || p === 'outerHTML') { return 'TrustedHTML'; }
      if (t === 'iframe' && p === 'srcdoc') { return 'TrustedHTML'; }
      if (t === 'script') {
        if (p === 'src') { return 'TrustedScriptURL'; }
        if (p === 'text' || p === 'textContent' || p === 'innerText') {
          return 'TrustedScript';
        }
      }
      return null;
    }
  };
  function isBrand(v, C) {
    return v !== null && typeof v === 'object' && hasOwn.call(v, TEXT) &&
           Object.getPrototypeOf(v) === C.prototype;
  }
  Object.keys(methods).forEach(function (k) {
    Object.defineProperty(Factory.prototype, k,
      { value: methods[k], writable: true, enumerable: true,
        configurable: true });
  });
  var emptyHTML = make(HTML, ''), emptyScript = make(Script, '');
  [['emptyHTML', function () { return emptyHTML; }],
   ['emptyScript', function () { return emptyScript; }],
   ['defaultPolicy', function () { return defaultPolicy; }]
  ].forEach(function (g) {
    Object.defineProperty(Factory.prototype, g[0], {
      get: Object.getOwnPropertyDescriptor(
        { get [g[0]]() { return g[1](); } }, g[0]).get,
      enumerable: true, configurable: true });
  });

  var factory = Object.create(Factory.prototype);
  Object.defineProperty(global, 'trustedTypes', {
    get: Object.getOwnPropertyDescriptor(
      { get trustedTypes() { return factory; } }, 'trustedTypes').get,
    enumerable: true, configurable: true });
}(this));
} catch (e) { }

/* ---- DOM members where Firefox 153 keeps them ----------------------------
 *
 * The members of Element, HTMLElement and Document compared with Firefox
 * 153's (Object.getOwnPropertyNames of each prototype, in both browsers):
 *
 *  - style, tabIndex, focus(), blur(), dataset and nonce sat on
 *    Element.prototype, where the bindings put them so that SVG nodes --
 *    wrapped with a prototype of their own -- would find them too. Firefox
 *    has them on HTMLElement and SVGElement; they move to both here, and
 *    attachInternals() to HTMLElement alone. getNumberOfChars(), x, y,
 *    width, height and viewBox, the polyfill's SVG helpers, move to the SVG
 *    prototype; mozRequestFullScreen() the other way, up to Element.
 *  - onautocomplete, onautocompleteerror, onshow, onsort, document.origin
 *    and document.xmlVersion are names no Firefox has: gone.
 *  - Firefox's own were missing: the ARIA reflection (ariaLabel and its
 *    kin read and write the aria-* attributes; the element-reference ones
 *    answer null), role, the event handler attributes of newer events,
 *    and a few members with obvious behaviour (checkVisibility, getHTML,
 *    moveBefore, the prefixed matches, scrollTopMax, document.charset...).
 *
 * Left out on purpose: adoptedStyleSheets (Lit and others would switch to
 * constructable stylesheets, which are not here), startViewTransition and
 * timeline -- a page that finds those uses them.
 */
try {
(function (global) {
  var hasOwn = Object.prototype.hasOwnProperty;
  var El = global.Element && global.Element.prototype;
  var HE = global.HTMLElement && global.HTMLElement.prototype;
  var DP = global.Document && global.Document.prototype;
  var SV = (typeof global.__nsSvgProto === 'function') ?
           global.__nsSvgProto() : null;

  if (!El || !HE || HE === El) {
    return;
  }
  if (!SV || typeof SV !== 'object' || SV === El || SV === HE) {
    SV = null;
  }

  function move(from, name, targets) {
    var d = Object.getOwnPropertyDescriptor(from, name), i, all = true;

    if (!d) {
      return;
    }
    for (i = 0; i < targets.length; i++) {
      if (!targets[i]) {
        all = false;
      } else if (!hasOwn.call(targets[i], name)) {
        Object.defineProperty(targets[i], name, d);
      }
    }
    /* only once every kind of element that answers it has its own copy */
    if (all) {
      delete from[name];
    }
  }
  ['style', 'tabIndex', 'focus', 'blur', 'dataset', 'nonce'].forEach(
    function (n) { move(El, n, [HE, SV]); });
  move(El, 'attachInternals', [HE]);
  ['getNumberOfChars', 'height', 'width', 'x', 'y', 'viewBox'].forEach(
    function (n) { move(El, n, [SV]); });
  move(HE, 'mozRequestFullScreen', [El]);
  /* HTMLImageElement.x / .y (CSSOM View) rode on the SVG helpers while
   * those sat on Element.prototype, and left with them. Firefox has both:
   * the image's border edge in page coordinates. */
  (function () {
    var IP = global.HTMLImageElement && global.HTMLImageElement.prototype;

    if (!IP) {
      return;
    }
    [['x', 'left', 'scrollX'], ['y', 'top', 'scrollY']].forEach(function (d) {
      if (d[0] in IP) {
        return;
      }
      Object.defineProperty(IP, d[0], {
        get: function () {
          var r = this.getBoundingClientRect();

          return Math.round(r[d[1]] + (global[d[2]] || 0));
        },
        enumerable: true, configurable: true
      });
    });
  }());

  ['onautocomplete', 'onautocompleteerror', 'onshow', 'onsort'].forEach(
    function (n) {
      delete HE[n];
      if (DP) {
        delete DP[n];
      }
    });
  if (DP) {
    delete DP.origin;
    delete DP.xmlVersion;
  }

  function put(o, name, d) {
    if (o && !hasOwn.call(o, name)) {
      d.enumerable = true;
      d.configurable = true;
      Object.defineProperty(o, name, d);
    }
  }
  function acc(name, get, set) {
    var o = { get [name]() { return get.call(this); },
              set [name](v) { set.call(this, v); } };
    var d = Object.getOwnPropertyDescriptor(o, name);

    return set ? { get: d.get, set: d.set } : { get: d.get };
  }
  function fn(name, len, body) {
    var f = { [name]() { return body.apply(this, arguments); } }[name];

    Object.defineProperty(f, 'length', { value: len, configurable: true });
    return { value: f, writable: true };
  }
  function reflect(o, name, attr, bool) {
    put(o, name, acc(name, function () {
      return bool ? this.hasAttribute(attr) : this.getAttribute(attr);
    }, function (v) {
      if (bool) {
        if (v) { this.setAttribute(attr, ''); } else { this.removeAttribute(attr); }
      } else if (v === null) {
        this.removeAttribute(attr);
      } else {
        this.setAttribute(attr, String(v));
      }
    }));
  }

  /* on<type> event handler attributes: the handler set here is called for
   * that event on this target, and returning false cancels it */
  var HKEY = typeof Symbol === 'function' ?
             Symbol.for('netsurf.handlerAttributes') : '__nsHandlerAttrs';
  function handler(o, type) {
    var name = 'on' + type;

    put(o, name, acc(name, function () {
      var m = this[HKEY];

      return (m && m[type] && m[type].f) || null;
    }, function (v) {
      var m = this[HKEY], self = this, rec;

      if (!m) {
        m = {};
        try {
          Object.defineProperty(this, HKEY, { value: m });
        } catch (e) { return; }
      }
      rec = m[type];
      if (rec) {
        this.removeEventListener(type, rec.l);
        delete m[type];
      }
      if (typeof v === 'function' || (v !== null && typeof v === 'object')) {
        rec = { f: v, l: function (e) {
          var r = typeof rec.f === 'function' ? rec.f.call(self, e) : undefined;

          if (r === false) {
            e.preventDefault();
          }
        } };
        m[type] = rec;
        this.addEventListener(type, rec.l);
      }
    }));
  }

  'Atomic AutoComplete BrailleLabel BrailleRoleDescription Busy Checked ColCount ColIndex ColIndexText ColSpan Current Description Disabled Expanded HasPopup Hidden Invalid KeyShortcuts Label Level Live Modal MultiLine MultiSelectable Orientation Placeholder PosInSet Pressed ReadOnly Relevant Required RoleDescription RowCount RowIndex RowIndexText RowSpan Selected SetSize Sort ValueMax ValueMin ValueNow ValueText'.split(' ').forEach(function (n) {
    reflect(El, 'aria' + n, 'aria-' + n.toLowerCase(), false);
  });
  'ActiveDescendantElement ControlsElements DescribedByElements DetailsElements ErrorMessageElements FlowToElements LabelledByElements OwnsElements'.split(' ').forEach(function (n) {
    put(El, 'aria' + n, acc('aria' + n, function () { return null; },
                            function (v) { }));
  });
  reflect(El, 'role', 'role', false);
  put(El, 'ariaNotify', fn('ariaNotify', 1, function () { }));
  put(El, 'checkVisibility', fn('checkVisibility', 0, function () {
    return this.isConnected !== false && this.getClientRects().length > 0;
  }));
  put(El, 'getHTML', fn('getHTML', 0, function () { return this.innerHTML; }));
  put(El, 'setHTML', fn('setHTML', 1, function (h) { this.innerHTML = h; }));
  put(El, 'setHTMLUnsafe', fn('setHTMLUnsafe', 1,
                              function (h) { this.innerHTML = h; }));
  put(El, 'moveBefore', fn('moveBefore', 2, function (n, r) {
    this.insertBefore(n, r);
  }));
  put(El, 'mozMatchesSelector', fn('mozMatchesSelector', 1,
                                   function (s) { return this.matches(s); }));
  put(El, 'webkitMatchesSelector', fn('webkitMatchesSelector', 1,
                                      function (s) { return this.matches(s); }));
  put(El, 'releaseCapture', fn('releaseCapture', 0, function () { }));
  put(El, 'setCapture', fn('setCapture', 0, function () { }));
  put(El, 'requestPointerLock', fn('requestPointerLock', 0, function () {
    return Promise.reject(new TypeError('Pointer lock is not available.'));
  }));
  put(El, 'currentCSSZoom', acc('currentCSSZoom', function () { return 1; }));
  put(El, 'scrollLeftMax', acc('scrollLeftMax', function () {
    return Math.max(0, this.scrollWidth - this.clientWidth);
  }));
  put(El, 'scrollTopMax', acc('scrollTopMax', function () {
    return Math.max(0, this.scrollHeight - this.clientHeight);
  }));
  handler(El, 'fullscreenchange');
  handler(El, 'fullscreenerror');

  reflect(HE, 'autocapitalize', 'autocapitalize', false);
  reflect(HE, 'enterKeyHint', 'enterkeyhint', false);
  reflect(HE, 'inputMode', 'inputmode', false);
  reflect(HE, 'autofocus', 'autofocus', true);
  reflect(HE, 'inert', 'inert', true);
  put(HE, 'autocorrect', acc('autocorrect', function () {
    return this.getAttribute('autocorrect') !== 'off';
  }, function (v) { this.setAttribute('autocorrect', v ? 'on' : 'off'); }));
  'animationcancel animationend animationiteration animationstart auxclick beforeinput beforematch beforetoggle command contentvisibilityautostatechange contextlost contextrestored copy cut formdata mozfullscreenchange mozfullscreenerror paste pointerrawupdate scrollend securitypolicyviolation selectionchange selectstart slotchange transitioncancel transitionend transitionrun transitionstart webkitanimationend webkitanimationiteration webkitanimationstart webkittransitionend'.split(' ').forEach(function (t) {
    handler(HE, t);
  });

  if (DP) {
    'animationcancel animationend animationiteration animationstart auxclick beforeinput beforematch beforetoggle command contentvisibilityautostatechange contextlost contextrestored copy cut formdata mozfullscreenchange mozfullscreenerror paste pointerrawupdate scrollend securitypolicyviolation selectionchange selectstart slotchange transitioncancel transitionend transitionrun transitionstart webkitanimationend webkitanimationiteration webkitanimationstart webkittransitionend fullscreenchange fullscreenerror pointerlockchange pointerlockerror visibilitychange'.split(' ').forEach(function (t) {
      handler(DP, t);
    });
    put(DP, 'charset', acc('charset', function () {
      return this.characterSet;
    }));
    put(DP, 'rootElement', acc('rootElement', function () { return null; }));
    put(DP, 'activeViewTransition', acc('activeViewTransition',
                                        function () { return null; }));
    put(DP, 'pictureInPictureElement', acc('pictureInPictureElement',
                                           function () { return null; }));
    put(DP, 'pictureInPictureEnabled', acc('pictureInPictureEnabled',
                                           function () { return false; }));
    put(DP, 'pointerLockElement', acc('pointerLockElement',
                                      function () { return null; }));
    put(DP, 'lastStyleSheetSet', acc('lastStyleSheetSet',
                                     function () { return null; }));
    put(DP, 'preferredStyleSheetSet', acc('preferredStyleSheetSet',
                                          function () { return ''; }));
    put(DP, 'selectedStyleSheetSet', acc('selectedStyleSheetSet',
                                         function () { return ''; },
                                         function (v) { }));
    put(DP, 'styleSheetSets', acc('styleSheetSets',
                                  function () { return []; }));
    put(DP, 'fragmentDirective', acc('fragmentDirective', function () {
      return {};
    }));
    put(DP, 'ariaNotify', fn('ariaNotify', 1, function () { }));
    /* Backed by the native hit test (Document.bnd __nsCaretAt). */
    put(DP, 'caretPositionFromPoint', fn('caretPositionFromPoint', 2,
                                         function (x, y) {
      var r = typeof this.__nsCaretAt === 'function' ?
          this.__nsCaretAt(x, y) : null;
      var doc = this;

      if (!r) return null;
      return {
        offsetNode: r[0], offset: r[1],
        getClientRect: function () {
          var rg = doc.createRange();

          rg.setStart(r[0], r[1]);
          rg.collapse(true);
          return rg.getBoundingClientRect();
        }
      };
    }));
    put(DP, 'caretRangeFromPoint', fn('caretRangeFromPoint', 0,
                                      function (x, y) {
      var r = typeof this.__nsCaretAt === 'function' ?
          this.__nsCaretAt(x, y) : null;
      var rg;

      if (!r) return null;
      rg = this.createRange();
      rg.setStart(r[0], r[1]);
      rg.collapse(true);
      return rg;
    }));
    put(DP, 'createCDATASection', fn('createCDATASection', 1, function () {
      throw new DOMException('Operation is not supported',
                             'NotSupportedError');
    }));
    put(DP, 'enableStyleSheetsForSet', fn('enableStyleSheetsForSet', 1,
                                          function () { }));
    put(DP, 'exitPictureInPicture', fn('exitPictureInPicture', 0, function () {
      return Promise.reject(new DOMException('No picture-in-picture element',
                                             'InvalidStateError'));
    }));
    put(DP, 'exitPointerLock', fn('exitPointerLock', 0, function () { }));
    put(DP, 'hasStorageAccess', fn('hasStorageAccess', 0, function () {
      return Promise.resolve(true);
    }));
    put(DP, 'requestStorageAccess', fn('requestStorageAccess', 0,
                                       function () { return Promise.resolve(); }));
    put(DP, 'moveBefore', fn('moveBefore', 2, function (n, r) {
      this.insertBefore(n, r);
    }));
    put(DP, 'mozSetImageElement', fn('mozSetImageElement', 2, function () { }));
    put(DP, 'releaseCapture', fn('releaseCapture', 0, function () { }));
  }
}(this));
} catch (e) { }

/* ---- member descriptors as Firefox 153 has them ---------------------------
 *
 * Same members, different descriptors: the generated bindings make most
 * methods and accessors non-enumerable and give functions the length of
 * their C argument list, generics.js's wrappers have their own lengths and
 * names (addEventListener was "etAdd", length 3), and interface constants
 * came out writable. Each entry is Firefox's descriptor for the member,
 * from a dump of both browsers (2026-09-28): f<length> with E(numerable),
 * C(onfigurable), W(ritable) for a method, g/gs for an accessor, v for a
 * constant. The function objects are the ones already there; only their
 * length and name and the property's flags change.
 */
try {
(function (global) {
  var T = "AbortController.abort=f0ECW;" +
    "Blob.slice=f0ECW;" +
    "Cache.matchAll=f0ECW;" +
    "CanvasRenderingContext2D.setTransform=f0ECW;" +
    "CompositionEvent.initCompositionEvent=f1ECW;" +
    "CustomEvent.initCustomEvent=f1ECW;" +
    "DOMException.constructor=f0CW;" +
    "DOMMatrix.constructor=f0CW;" +
    "DOMMatrix.multiplySelf=f0ECW;" +
    "DOMMatrix.preMultiplySelf=f0ECW;" +
    "DOMMatrix.rotateAxisAngleSelf=f0ECW;" +
    "DOMMatrix.rotateFromVectorSelf=f0ECW;" +
    "DOMMatrix.rotateSelf=f0ECW;" +
    "DOMMatrix.scale3dSelf=f0ECW;" +
    "DOMMatrix.scaleSelf=f0ECW;" +
    "DOMMatrix.skewXSelf=f0ECW;" +
    "DOMMatrix.skewYSelf=f0ECW;" +
    "DOMMatrix.translateSelf=f0ECW;" +
    "DOMRect.constructor=f0CW;" +
    "DOMTokenList.toString=f0ECW;" +
    "Document.createExpression=f1ECW;" +
    "Document.createNSResolver=f1ECW;" +
    "Document.createNodeIterator=f1ECW;" +
    "Document.createTreeWalker=f1ECW;" +
    "Document.evaluate=f2ECW;" +
    "Document.fullscreen=gsEC;" +
    "Document.fullscreenElement=gsEC;" +
    "Document.fullscreenEnabled=gsEC;" +
    "Document.getAnimations=f0ECW;" +
    "Document.getSelection=f0ECW;" +
    "Document.replaceChildren=f0ECW;" +
    "DocumentFragment.replaceChildren=f0ECW;" +
    "Element.assignedSlot=gEC;" +
    "Element.attachShadow=f1ECW;" +
    "Element.getAnimations=f0ECW;" +
    "Element.insertAdjacentElement=f2ECW;" +
    "Element.insertAdjacentHTML=f2ECW;" +
    "Element.insertAdjacentText=f2ECW;" +
    "Element.replaceChildren=f0ECW;" +
    "Element.scroll=f0ECW;" +
    "Element.scrollBy=f0ECW;" +
    "Element.scrollTo=f0ECW;" +
    "Element.shadowRoot=gEC;" +
    "Element.slot=gsEC;" +
    "Event.initEvent=f1ECW;" +
    "EventTarget.addEventListener=f2ECW;" +
    "EventTarget.dispatchEvent=f1ECW;" +
    "EventTarget.removeEventListener=f2ECW;" +
    "FileReader.DONE=vE;" +
    "FileReader.EMPTY=vE;" +
    "FileReader.LOADING=vE;" +
    "FileReader.constructor=f0CW;" +
    "FileReader.readAsText=f1ECW;" +
    "FontFace.loaded=gEC;" +
    "FormData.append=f2ECW;" +
    "FormData.forEach=f1ECW;" +
    "FormData.set=f2ECW;" +
    "HTMLAnchorElement.toString=f0ECW;" +
    "HTMLCanvasElement.toBlob=f1ECW;" +
    "HTMLElement.attachInternals=f0ECW;" +
    "HTMLMediaElement.load=f0ECW;" +
    "HTMLSlotElement.assignedElements=f0ECW;" +
    "HTMLSlotElement.assignedNodes=f0ECW;" +
    "HTMLSlotElement.name=gsEC;" +
    "Headers.forEach=f1ECW;" +
    "IDBFactory.open=f1ECW;" +
    "KeyboardEvent.initKeyboardEvent=f1ECW;" +
    "MediaQueryList.constructor=f0CW;" +
    "MediaQueryList.matches=gEC;" +
    "MouseEvent.initMouseEvent=f1ECW;" +
    "MouseEvent.initNSMouseEvent=f1ECW;" +
    "MouseEvent.offsetX=gEC;" +
    "MouseEvent.offsetY=gEC;" +
    "MutationObserver.observe=f1ECW;" +
    "Navigator.registerProtocolHandler=f2ECW;" +
    "Node.getRootNode=f0ECW;" +
    "NodeIterator.constructor=f0CW;" +
    "NodeList.forEach=f1ECW;" +
    "OffscreenCanvas.convertToBlob=f0ECW;" +
    "OffscreenCanvas.getContext=f1ECW;" +
    "OffscreenCanvas.height=gsEC;" +
    "OffscreenCanvas.width=gsEC;" +
    "Path2D.addPath=f1ECW;" +
    "Path2D.arc=f5ECW;" +
    "Path2D.arcTo=f5ECW;" +
    "Path2D.bezierCurveTo=f6ECW;" +
    "Path2D.ellipse=f7ECW;" +
    "Path2D.lineTo=f2ECW;" +
    "Path2D.moveTo=f2ECW;" +
    "Path2D.quadraticCurveTo=f4ECW;" +
    "Path2D.rect=f4ECW;" +
    "Path2D.roundRect=f4ECW;" +
    "Performance.clearMarks=f0ECW;" +
    "Performance.clearMeasures=f0ECW;" +
    "Performance.constructor=f0CW;" +
    "Performance.getEntriesByName=f1ECW;" +
    "Performance.mark=f1ECW;" +
    "Performance.measure=f1ECW;" +
    "Performance.setResourceTimingBufferSize=f1ECW;" +
    "PerformanceNavigationTiming.constructor=f0CW;" +
    "Range.END_TO_END=vE;" +
    "Range.END_TO_START=vE;" +
    "Range.START_TO_END=vE;" +
    "Range.START_TO_START=vE;" +
    "Range.collapse=f0ECW;" +
    "Range.constructor=f0CW;" +
    "ReadableStream.cancel=f0ECW;" +
    "ReadableStream.constructor=f0CW;" +
    "Response.body=gEC;" +
    "Response.constructor=f0CW;" +
    "Selection.addRange=f1ECW;" +
    "Selection.anchorNode=gEC;" +
    "Selection.anchorOffset=gEC;" +
    "Selection.collapse=f1ECW;" +
    "Selection.containsNode=f1ECW;" +
    "Selection.extend=f1ECW;" +
    "Selection.focusNode=gEC;" +
    "Selection.focusOffset=gEC;" +
    "Selection.isCollapsed=gEC;" +
    "Selection.modify=f0ECW;" +
    "Selection.rangeCount=gEC;" +
    "Selection.type=gEC;" +
    "ShadowRoot.innerHTML=gsEC;" +
    "Text.assignedSlot=gEC;" +
    "TextEncoder.encode=f0ECW;" +
    "TreeWalker.constructor=f0CW;" +
    "UIEvent.initUIEvent=f1ECW;" +
    "Worker.postMessage=f1ECW;" +
    "WritableStream.abort=f0ECW;" +
    "WritableStream.constructor=f0CW;" +
    "XMLHttpRequest.open=f2ECW;" +
    "XMLHttpRequest.send=f0ECW;" +
    "XPathResult.ANY_TYPE=vE;" +
    "XPathResult.ANY_UNORDERED_NODE_TYPE=vE;" +
    "XPathResult.BOOLEAN_TYPE=vE;" +
    "XPathResult.FIRST_ORDERED_NODE_TYPE=vE;" +
    "XPathResult.NUMBER_TYPE=vE;" +
    "XPathResult.ORDERED_NODE_ITERATOR_TYPE=vE;" +
    "XPathResult.ORDERED_NODE_SNAPSHOT_TYPE=vE;" +
    "XPathResult.STRING_TYPE=vE;" +
    "XPathResult.UNORDERED_NODE_ITERATOR_TYPE=vE;" +
    "XPathResult.UNORDERED_NODE_SNAPSHOT_TYPE=vE;";

  /* How many members of P hold each function: one scan per prototype
   * instead of one per table entry. Kept current below when a member is
   * given a wrapper of its own -- nothing else here changes a value. */
  var uses = new Map();
  function usesOf(P) {
    var m = uses.get(P), n, i, o;

    if (m) {
      return m;
    }
    m = new Map();
    n = Object.getOwnPropertyNames(P);
    for (i = 0; i < n.length; i++) {
      o = Object.getOwnPropertyDescriptor(P, n[i]);
      if (o && typeof o.value === 'function') {
        m.set(o.value, (m.get(o.value) || 0) + 1);
      }
    }
    uses.set(P, m);
    return m;
  }
  T.split(';').forEach(function (e) {
    var eq = e.indexOf('='), dot = e.indexOf('.');
    var iface = e.slice(0, dot), name = e.slice(dot + 1, eq);
    var want = e.slice(eq + 1), C = global[iface], P, d, m, f0 = null;

    if (eq < 0 || typeof C !== 'function' || !C.prototype) {
      return;
    }
    P = C.prototype;
    d = Object.getOwnPropertyDescriptor(P, name);
    if (!d || !d.configurable) {
      return;
    }
    try {
      if (want.charAt(0) === 'f' && typeof d.value === 'function') {
        /* A function two members share (Element's scroll and scrollTo)
         * gets a wrapper per member first, as the walk below would give
         * it: then each can carry its own length and name. */
        m = usesOf(P);
        if (name !== 'constructor' &&
            Object.prototype.hasOwnProperty.call(d.value, 'prototype') &&
            !/^[A-Z]/.test(name) && m.get(d.value) > 1) {
          f0 = d.value;
          d.value = shapeWrap(d.value, name, 'value');
        }
        /* not a function this prototype shares between members */
        if (name !== 'constructor' &&
            (f0 !== null || m.get(d.value) === 1)) {
          Object.defineProperty(d.value, 'length', {
            value: parseInt(want.slice(1), 10), configurable: true });
          Object.defineProperty(d.value, 'name', {
            value: name, configurable: true });
        }
        d.enumerable = want.indexOf('E') >= 0;
      } else if (want.charAt(0) === 'g') {
        d.enumerable = want.indexOf('E') >= 0;
        if (want.charAt(1) === 's' && !d.set) {
          /* [LegacyLenientSetter]: assigning does nothing, and throws
           * nothing */
          d.set = Object.getOwnPropertyDescriptor({ set [name](v) { } },
                                                  name).set;
        }
      } else if (want.charAt(0) === 'v') {
        d.enumerable = want.indexOf('E') >= 0;
        d.writable = want.indexOf('W') >= 0;
        d.configurable = want.indexOf('C') >= 0;
      }
      Object.defineProperty(P, name, d);
      if (f0 !== null) {
        m.set(f0, m.get(f0) - 1);
        m.set(d.value, 1);
      }
    } catch (x) { }
  });
}(this));
} catch (e) { }

/* ---- an empty Window.prototype, per realm --------------------------------
 *
 * Firefox 153's Window.prototype holds nothing but its constructor: every
 * window member is an own property of the window (the section above copies
 * ours there). Here the bindings' Window.prototype still carried all 362 of
 * them, and it cannot simply be emptied -- same-origin frames share it, and
 * a frame whose polyfill runs later would find the members gone.
 *
 * So each realm gets a prototype and a Window of its own: an empty object
 * in the old one's place in the window's chain (so EventTarget and the
 * named-properties object still follow), with the constructor and
 * @@toStringTag Firefox has there, and a Window interface object whose
 * prototype it is. Whatever lived only on the shared prototype is first
 * copied onto the window, so nothing a page reads goes missing.
 */
try {
(function (global) {
  var TAG = typeof Symbol === 'function' ? Symbol.toStringTag : null;
  var old = Object.getPrototypeOf(global), W = global.Window, P, NW, names, i, d;

  if (!old || typeof W !== 'function' || W.prototype !== old ||
      Object.getOwnPropertyNames(old).length <= 2) {
    return;
  }
  names = Object.getOwnPropertyNames(old);
  for (i = 0; i < names.length; i++) {
    if (names[i] === 'constructor' ||
        Object.prototype.hasOwnProperty.call(global, names[i])) {
      continue;
    }
    d = Object.getOwnPropertyDescriptor(old, names[i]);
    try { Object.defineProperty(global, names[i], d); } catch (e) { }
  }
  NW = { Window: function () {
    throw new TypeError('Illegal constructor.');
  } }.Window;
  Object.defineProperty(NW, 'length', { value: 0, configurable: true });
  P = Object.create(Object.getPrototypeOf(old));
  Object.defineProperty(P, 'constructor', { value: NW, writable: true,
                                            configurable: true });
  if (TAG) {
    Object.defineProperty(P, TAG, { value: 'Window', configurable: true });
  }
  Object.defineProperty(NW, 'prototype', { value: P, writable: false });
  try { Object.setPrototypeOf(NW, Object.getPrototypeOf(W)); } catch (e) { }
  /* the TEMPORARY/PERSISTENT-style constants Firefox keeps on the
   * interface object itself come along */
  Object.getOwnPropertyNames(W).forEach(function (n) {
    if (n !== 'length' && n !== 'name' && n !== 'prototype' &&
        !Object.prototype.hasOwnProperty.call(NW, n)) {
      try {
        Object.defineProperty(NW, n, Object.getOwnPropertyDescriptor(W, n));
      } catch (e) { }
    }
  });
  Object.setPrototypeOf(global, P);
  if (Object.getPrototypeOf(global) === P) {
    Object.defineProperty(global, 'Window', { value: NW, writable: true,
                                              configurable: true });
  }
}(this));
} catch (e) { }

/* ---- the platform's functions shaped like natives ---------------------------
 *
 * A function written as `function () {}` carries an own, non-configurable
 * `prototype`. No native method or accessor has one, so
 * `'prototype' in navigator.sendBeacon` -- or Function.prototype.toString
 * having a .prototype -- gives the implementation away however native its
 * source text reads (bot checks test it; compared against Firefox 153,
 * 2026-09-28). The property cannot be deleted, so such a function is
 * replaced by a method-syntax wrapper (those have none) with the same name
 * and length that calls it. A function not under this realm's
 * Function.prototype is re-parented onto it.
 *
 * Walked: every interface prototype and interface object on the window,
 * navigator's prototype, and the window's own functions.
 *
 * No "does it read as native" test: at this point every function with a
 * `prototype` comes from polyfill.js or generics.js, which the engine
 * already prints as native (quickjs.c, js_function_toString).
 */
try {
(function (global) {
  var FP = Function.prototype;
  var hasOwn = Object.prototype.hasOwnProperty;
  var done = new Set();
  var methodize = global['\x01\x01NSK_methodize'];
  var named = new Map();

  /* Same test as /^[A-Z]/, without running a regexp per member. */
  function upper(s) {
    var c = s.charCodeAt(0);
    return c >= 65 && c <= 90;
  }
  /* The name a wrapper would have carried: the accessor's "get x"/"set x",
   * else the function's own name, else the member's. */
  function wantName(own, name, kind) {
    return kind === 'get' ? 'get ' + name :
           kind === 'set' ? 'set ' + name : (own || name);
  }
  function fix(f, name, kind) {
    var want;

    if (typeof f !== 'function') {
      return f;
    }
    if (hasOwn.call(f, 'prototype') && !upper(name)) {
      /* In place when the engine can (nsq_run_shape lends the helper): no
       * wrapper to build, and no extra frame on every call. */
      want = wantName(f.name, name, kind);
      if (typeof methodize === 'function' && methodize(f)) {
        named.set(f, f.name);
        if (f.name !== want) {
          try {
            Object.defineProperty(f, 'name', { value: want,
                                               configurable: true });
          } catch (e) { }
        }
      } else {
        f = shapeWrap(f, name, kind);
      }
    } else if (named.has(f) &&
               f.name !== wantName(named.get(f), name, kind)) {
      /* one function under a second member, which wants its own name */
      want = wantName(named.get(f), name, kind);
      f = shapeWrap(f, name, kind);
      try {
        Object.defineProperty(f, 'name', { value: want, configurable: true });
      } catch (e) { }
    }
    if (Object.getPrototypeOf(f) !== FP) {
      try { Object.setPrototypeOf(f, FP); } catch (e) { }
    }
    return f;
  }
  function walk(o) {
    var names, i, k, d, nd, v, g, st, nv, ng, ns, isv;

    if (!o || (typeof o !== 'object' && typeof o !== 'function') ||
        done.has(o)) {
      return;
    }
    done.add(o);
    try { names = Object.getOwnPropertyNames(o); } catch (e) { return; }
    for (i = 0; i < names.length; i++) {
      k = names[i];
      if (k === 'constructor' || k === 'prototype' || k === 'caller' ||
          k === 'arguments') {
        continue;
      }
      try { d = Object.getOwnPropertyDescriptor(o, k); } catch (e) { continue; }
      if (!d || !d.configurable) {
        continue;
      }
      v = d.value;
      g = d.get;
      st = d.set;
      isv = typeof v === 'function' && !upper(k);
      nv = isv ? fix(v, k, 'value') : v;
      ng = typeof g === 'function' ? fix(g, k, 'get') : g;
      ns = typeof st === 'function' ? fix(st, k, 'set') : st;
      if (nv !== v || ng !== g || ns !== st) {
        nd = {};
        if (isv) {
          nd.value = nv;
        }
        if (typeof g === 'function') {
          nd.get = ng;
        }
        if (typeof st === 'function') {
          nd.set = ns;
        }
        try { Object.defineProperty(o, k, nd); } catch (e) { }
      }
    }
  }

  /* Function.prototype.toString first: everything above answers through
   * it, and it is the first thing such a check looks at. */
  walk(FP);
  var names, i, C;
  try { names = Object.getOwnPropertyNames(global); } catch (e) { names = []; }
  for (i = 0; i < names.length; i++) {
    try { C = global[names[i]]; } catch (e) { continue; }
    if (typeof C === 'function' && /^[A-Z]/.test(names[i])) {
      if (Object.getPrototypeOf(C) !== FP &&
          !(typeof Object.getPrototypeOf(C) === 'function' &&
            /^[A-Z]/.test(Object.getPrototypeOf(C).name || ''))) {
        try { Object.setPrototypeOf(C, FP); } catch (e) { }
      }
      walk(C);
      if (C.prototype && typeof C.prototype === 'object') {
        walk(C.prototype);
      }
    }
  }
  walk(global);
  if (global.navigator) {
    walk(Object.getPrototypeOf(global.navigator));
  }
  if (global.document) {
    walk(Object.getPrototypeOf(global.document));
  }
}(this));
} catch (e) { }
};
try {
  Object.defineProperty(outer, '\x01\x01NSK_ffShape', { value: shape,
                        writable: true, configurable: true });
} catch (e) { }
})
