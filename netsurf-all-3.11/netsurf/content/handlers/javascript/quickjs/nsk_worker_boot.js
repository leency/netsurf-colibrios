/*
 * The global scope of a worker running on its own thread (nsk_worker.c).
 *
 * This runtime shares nothing with the page's: it is a bare QuickJS
 * context, so everything a DedicatedWorkerGlobalScope has beyond the
 * language itself is built here, on a handful of natives (`nat`):
 *
 *   post(env)              an envelope to the page, structured-cloned
 *   requestSync(env, ms)   the same, then block for the page's answer
 *   now()                  monotonic ms
 *   random(u8)             fill with CSPRNG bytes
 *   digest(name, u8)       SHA-1/256/384/512 -> ArrayBuffer
 *   clone(v)               structuredClone
 *   close()                self.close()
 *   drain()                run the microtask queue
 *   evalScript(src, name)  a classic script, with a file name
 *   utf8Encode / utf8Decode
 *
 * Everything that needs the browser proper -- the network, above all --
 * goes to the page as an envelope and comes back as one. The envelopes
 * (`t` is the kind):
 *
 *   page -> worker   msg {data, ports}      a postMessage to the worker
 *                    port {k, data, ports}  a message on a bridged port
 *                    pclose {k}             the page closed its end
 *                    fetchres {id, ...}     the answer to a fetch
 *                    msgerr                 a message that would not read
 *   worker -> page   msg / port / pclose    the same, the other way
 *                    fetch {id, ...}        please fetch this for me
 *                    err {message, ...}     an uncaught error
 *                    log {s}                a console line
 *                    closed                 self.close() was called
 *
 * PORTS cross as keys. A port shipped out of this worker is kept here
 * (entangled with its local peer) under a key 'wN'; the page gets a
 * stand-in with the same key, and what either end posts is routed by it.
 * A port the page ships in arrives as a stand-in keyed 'mN'. A stand-in
 * sent back where it came from ({back: 1}) turns into the real port again.
 *
 * The file's completion value is the function below; nsk_worker.c calls it
 * with the global object and the natives, and drives the returned api:
 * init(record), run(source), dispatch(envelope), tick() -> ms to the next
 * timer (-1 for none).
 */
(function (global, nat) {
  'use strict';

  var hasOwn = Object.prototype.hasOwnProperty;
  var slice = Array.prototype.slice;

  function def(obj, name, value) {
    Object.defineProperty(obj, name, {
      value: value, writable: true, configurable: true, enumerable: false
    });
  }

  function describe(e) {
    try {
      if (e && e.stack) {
        return String(e) + ' @ ' + String(e.stack).split('\n')[0];
      }
      return String(e);
    } catch (e2) {
      return '?';
    }
  }

  /* ---- talking to the page -------------------------------------------- */

  var logBudget = 200;

  function sendRaw(env) {
    nat.post(env);
  }

  /* A message the clone cannot carry as-is: try the JSON shape of it before
   * giving up, the way the same-thread worker effectively always allowed. */
  function send(env) {
    try {
      sendRaw(env);
    } catch (e) {
      var copy;

      try {
        copy = JSON.parse(JSON.stringify(env));
      } catch (e2) {
        throw new DOMException('The object could not be cloned: ' +
                               describe(e), 'DataCloneError');
      }
      sendRaw(copy);
    }
  }

  function log(s) {
    if (logBudget <= 0) {
      return;
    }
    logBudget--;
    try { sendRaw({ t: 'log', s: String(s).slice(0, 400) }); } catch (e) { }
  }

  /* ---- events ---------------------------------------------------------- */

  function Event(type, init) {
    if (!(this instanceof Event)) {
      throw new TypeError("Failed to construct 'Event': Please use the " +
                          "'new' operator");
    }
    init = init || {};
    this.type = String(type);
    this.bubbles = !!init.bubbles;
    this.cancelable = !!init.cancelable;
    this.composed = !!init.composed;
    this.defaultPrevented = false;
    this.target = null;
    this.currentTarget = null;
    this.srcElement = null;
    this.eventPhase = 0;
    /* Read-only: only the runtime's own dispatch (fire) marks an event
     * trusted. Cloudflare's worker evals a message only when
     * `e.isTrusted && e.origin === '' && e.source === null`. */
    Object.defineProperty(this, 'isTrusted', {
      value: false, enumerable: true, configurable: true
    });
    this.timeStamp = nat.now() - timeOrigin;
    this.returnValue = true;
    this.cancelBubble = false;
    def(this, '_stop', false);
  }
  Event.prototype.preventDefault = function () {
    if (this.cancelable) {
      this.defaultPrevented = true;
      this.returnValue = false;
    }
  };
  Event.prototype.stopPropagation = function () {
    this.cancelBubble = true;
  };
  Event.prototype.stopImmediatePropagation = function () {
    this._stop = true;
    this.cancelBubble = true;
  };
  Event.prototype.composedPath = function () {
    return this.currentTarget ? [this.currentTarget] : [];
  };
  Event.prototype.initEvent = function (type, bubbles, cancelable) {
    this.type = String(type);
    this.bubbles = !!bubbles;
    this.cancelable = !!cancelable;
  };
  Event.NONE = 0;
  Event.CAPTURING_PHASE = 1;
  Event.AT_TARGET = 2;
  Event.BUBBLING_PHASE = 3;

  function inherit(Child, Parent) {
    Child.prototype = Object.create(Parent.prototype);
    def(Child.prototype, 'constructor', Child);
    Object.setPrototypeOf(Child, Parent);
  }

  function MessageEvent(type, init) {
    Event.call(this, type, init);
    init = init || {};
    this.data = hasOwn.call(init, 'data') ? init.data : null;
    this.origin = init.origin !== undefined ? String(init.origin) : '';
    this.lastEventId = init.lastEventId !== undefined ?
      String(init.lastEventId) : '';
    this.source = init.source || null;
    this.ports = init.ports ? slice.call(init.ports) : [];
  }
  inherit(MessageEvent, Event);

  function ErrorEvent(type, init) {
    Event.call(this, type, init);
    init = init || {};
    this.message = init.message !== undefined ? String(init.message) : '';
    this.filename = init.filename !== undefined ? String(init.filename) : '';
    this.lineno = init.lineno | 0;
    this.colno = init.colno | 0;
    this.error = init.error !== undefined ? init.error : null;
  }
  inherit(ErrorEvent, Event);

  function CustomEvent(type, init) {
    Event.call(this, type, init);
    this.detail = init && init.detail !== undefined ? init.detail : null;
  }
  inherit(CustomEvent, Event);

  function PromiseRejectionEvent(type, init) {
    Event.call(this, type, init);
    this.promise = init ? init.promise : undefined;
    this.reason = init ? init.reason : undefined;
  }
  inherit(PromiseRejectionEvent, Event);

  /* Methods resolved through the global's prototype are called with an
   * undefined receiver when a script writes them bare (strict mode here),
   * so every EventTarget method maps that to the global. */
  function target(t) {
    return t == null ? global : t;
  }

  function listenersOf(t, create) {
    if (!hasOwn.call(t, '__nswListeners')) {
      if (!create) {
        return null;
      }
      def(t, '__nswListeners', {});
    }
    return t.__nswListeners;
  }

  function EventTarget() {
    if (!(this instanceof EventTarget)) {
      throw new TypeError("Failed to construct 'EventTarget': Please use " +
                          "the 'new' operator");
    }
  }

  EventTarget.prototype.addEventListener = function (type, fn, opts) {
    var t = target(this);
    var map, list, capture, i;

    if (fn == null) {
      return;
    }
    capture = typeof opts === 'boolean' ? opts : !!(opts && opts.capture);
    map = listenersOf(t, true);
    type = String(type);
    list = map[type] || (map[type] = []);
    for (i = 0; i < list.length; i++) {
      if (list[i].fn === fn && list[i].capture === capture) {
        return;
      }
    }
    list.push({ fn: fn, capture: capture,
                once: !!(opts && typeof opts === 'object' && opts.once) });
    if (t._nswOnListen) {
      t._nswOnListen(type);
    }
  };

  EventTarget.prototype.removeEventListener = function (type, fn, opts) {
    var t = target(this);
    var map = listenersOf(t, false);
    var list, capture, i;

    if (map === null) {
      return;
    }
    capture = typeof opts === 'boolean' ? opts : !!(opts && opts.capture);
    list = map[String(type)];
    if (!list) {
      return;
    }
    for (i = 0; i < list.length; i++) {
      if (list[i].fn === fn && list[i].capture === capture) {
        list.splice(i, 1);
        return;
      }
    }
  };

  EventTarget.prototype.dispatchEvent = function (ev) {
    fireAs(target(this), ev, false);
    return !ev.defaultPrevented;
  };

  /* Every caller of fire() but dispatchEvent is the runtime dispatching
   * an event of its own, which is a trusted one. */
  function fire(t, ev) {
    fireAs(t, ev, true);
  }

  /* Run the `on<type>` handler, then the listeners, in a copy of the list.
   * What a listener throws is reported, never propagated: it is a task
   * boundary in every real engine. */
  function fireAs(t, ev, trusted) {
    var map = listenersOf(t, false);
    var list, h, i, l, fn;

    if (trusted) {
      try {
        Object.defineProperty(ev, 'isTrusted', {
          value: true, enumerable: true, configurable: true
        });
      } catch (e) { }
    }

    try { ev.target = ev.target || t; } catch (e) { }
    try { ev.currentTarget = t; ev.eventPhase = 2; } catch (e) { }

    h = t['on' + ev.type];
    if (typeof h === 'function') {
      try {
        var r = h.call(t, ev);

        if (r === false && ev.type !== 'error') {
          ev.preventDefault();
        }
        if (ev.type === 'error' && r === true) {
          ev.preventDefault();
        }
      } catch (e) {
        reportError(e);
      }
    }
    list = map !== null ? map[ev.type] : null;
    if (list && list.length) {
      list = list.slice();
      for (i = 0; i < list.length && !ev._stop; i++) {
        l = list[i];
        if (l.once) {
          t.removeEventListener(ev.type, l.fn, l.capture);
        }
        fn = l.fn;
        try {
          if (typeof fn === 'function') {
            fn.call(t, ev);
          } else if (fn && typeof fn.handleEvent === 'function') {
            fn.handleEvent(ev);
          }
        } catch (e) {
          reportError(e);
        }
      }
    }
    try { ev.currentTarget = null; ev.eventPhase = 0; } catch (e) { }
  }

  /* ---- errors ---------------------------------------------------------- */

  function errorWhere(e) {
    var m, stack;

    try {
      stack = String((e && e.stack) || '');
    } catch (e2) {
      stack = '';
    }
    m = /at [^\n]*?\(?([^\s()]+):(\d+)(?::(\d+))?\)?/.exec(stack);
    if (m === null) {
      m = /@?([^\s@]+):(\d+):(\d+)/.exec(stack);
    }
    return m ? { filename: m[1], lineno: +m[2], colno: +(m[3] || 0) } :
      { filename: selfUrl, lineno: 0, colno: 0 };
  }

  var reporting = false;

  /* An uncaught error: `error` at the global first, and if nothing there
   * handled it, to the page, where the Worker object fires its own. */
  function reportError(e) {
    var where = errorWhere(e);
    var msg = 'Uncaught ' + (e && e.name ? e.name + ': ' + e.message :
                             String(e));
    var ev;

    if (reporting) {
      log('error while reporting an error: ' + describe(e));
      return;
    }
    reporting = true;
    try {
      ev = new ErrorEvent('error', {
        message: msg, filename: where.filename, lineno: where.lineno,
        colno: where.colno, error: e, cancelable: true
      });
      fire(global, ev);
      if (!ev.defaultPrevented) {
        log(msg + ' (' + where.filename + ':' + where.lineno + ')' +
            (e && e.stack ? ' | ' + String(e.stack).split('\n')
              .slice(0, 4).join(' < ') : ''));
        try {
          sendRaw({ t: 'err', message: msg, filename: where.filename,
                    lineno: where.lineno, colno: where.colno });
        } catch (e2) { }
      }
    } finally {
      reporting = false;
    }
  }

  /* ---- tasks and timers ------------------------------------------------ */

  var tasks = [];
  var timers = {};
  var timerCount = 0;
  var timerSeq = 0;

  function queueTask(fn) {
    tasks.push(fn);
  }

  function timerFn(fn) {
    if (typeof fn === 'function') {
      return fn;
    }
    var src = String(fn);

    return function () { (0, eval)(src); };
  }

  function addTimer(fn, ms, args, every) {
    var id = ++timerSeq;

    ms = +ms;
    if (!(ms > 0)) {
      ms = 0;
    }
    timers[id] = { fn: timerFn(fn), args: args, at: nat.now() + ms,
                   every: every ? Math.max(ms, 1) : 0, seq: id };
    timerCount++;
    return id;
  }

  function clearTimer(id) {
    id = +id;
    if (hasOwn.call(timers, id)) {
      delete timers[id];
      timerCount--;
    }
  }

  function setTimeout(fn, ms) {
    return addTimer(fn, ms, slice.call(arguments, 2), false);
  }

  function setInterval(fn, ms) {
    return addTimer(fn, ms, slice.call(arguments, 2), true);
  }

  function clearTimeout(id) {
    clearTimer(id);
  }

  function clearInterval(id) {
    clearTimer(id);
  }

  /* One turn of the loop: the queued tasks, then every timer that was due
   * when the turn began, in due order; a microtask checkpoint after each.
   * Answers how long until the next timer (0 if work is waiting). */
  function tick() {
    var now, due = [], k, t, i, list, fn;

    list = tasks;
    tasks = [];
    for (i = 0; i < list.length; i++) {
      try { list[i](); } catch (e) { reportError(e); }
      nat.drain();
    }

    if (timerCount > 0) {
      now = nat.now();
      for (k in timers) {
        if (hasOwn.call(timers, k) && timers[k].at <= now) {
          due.push(timers[k]);
        }
      }
      due.sort(function (a, b) {
        return a.at - b.at || a.seq - b.seq;
      });
      for (i = 0; i < due.length; i++) {
        t = due[i];
        if (timers[t.seq] !== t) {
          continue;		/* cleared by an earlier callback */
        }
        if (t.every) {
          t.at = nat.now() + t.every;
        } else {
          delete timers[t.seq];
          timerCount--;
        }
        fn = t.fn;
        try { fn.apply(global, t.args); } catch (e) { reportError(e); }
        nat.drain();
      }
    }

    if (tasks.length) {
      return 0;
    }
    if (timerCount === 0) {
      return -1;
    }
    now = nat.now();
    var next = Infinity;

    for (k in timers) {
      if (hasOwn.call(timers, k) && timers[k].at < next) {
        next = timers[k].at;
      }
    }
    next = Math.ceil(next - now);
    return next > 0 ? next : 0;
  }

  /* ---- MessagePort ----------------------------------------------------- */

  var shipped = {};	/* 'wN' -> our port that left (its peer stays) */
  var proxies = {};	/* 'mN' -> stand-in for a port the page kept */
  var portSeq = 0;

  function MessagePort() {
    throw new TypeError('Illegal constructor');
  }
  inherit(MessagePort, EventTarget);

  function makePort() {
    var p = Object.create(MessagePort.prototype);

    def(p, '_peer', null);
    def(p, '_queue', []);
    def(p, '_started', false);
    def(p, '_key', null);
    def(p, '_shipped', false);
    def(p, '_proxy', false);
    def(p, '_closed', false);
    def(p, '_onmessage', null);
    return p;
  }

  function isPort(v) {
    return v != null && typeof v === 'object' &&
      MessagePort.prototype.isPrototypeOf(v);
  }

  function transferPorts(transfer) {
    var list = transfer;
    var out = [];
    var i;

    if (list && typeof list === 'object' && !Array.isArray(list) &&
        typeof list.length !== 'number' && list.transfer) {
      list = list.transfer;	/* postMessage(data, {transfer}) */
    }
    if (!list || typeof list.length !== 'number') {
      return out;
    }
    for (i = 0; i < list.length; i++) {
      if (isPort(list[i])) {
        out.push(list[i]);
      }
    }
    return out;
  }

  /* Ports leaving for the page: keys, and the ports neutered here. */
  function shipPorts(ports) {
    var out = [];
    var i, p, key;

    for (i = 0; i < ports.length; i++) {
      p = ports[i];
      if (p._closed) {
        continue;
      }
      if (p._proxy) {
        /* The page's own port, going home. */
        delete proxies[p._key];
        out.push({ k: p._key, back: 1 });
        p._proxy = false;
        p._closed = true;
        p._key = null;
        continue;
      }
      if (p._shipped) {
        throw new DOMException('Port at index ' + i + ' is already ' +
                               'neutered.', 'DataCloneError');
      }
      key = 'w' + (++portSeq);
      p._shipped = true;
      p._key = key;
      shipped[key] = p;
      out.push({ k: key });
    }
    return out;
  }

  /* Ports arriving from the page. */
  function landPorts(descs) {
    var out = [];
    var i, d, p;

    if (!descs || typeof descs.length !== 'number') {
      return out;
    }
    for (i = 0; i < descs.length; i++) {
      d = descs[i];
      if (!d || typeof d.k !== 'string') {
        continue;
      }
      if (d.back) {
        /* One of ours, returned: live again, here. */
        p = shipped[d.k];
        if (p) {
          delete shipped[d.k];
          p._shipped = false;
          p._key = null;
          out.push(p);
        }
        continue;
      }
      p = proxies[d.k];
      if (!p) {
        p = makePort();
        p._proxy = true;
        p._key = d.k;
        proxies[d.k] = p;
      }
      out.push(p);
    }
    return out;
  }

  MessagePort.prototype._deliver = function (data, ports) {
    var ev = new MessageEvent('message', { data: data, ports: ports || [] });

    if (this._closed) {
      return;
    }
    if (!this._started) {
      this._queue.push(ev);
      return;
    }
    fire(this, ev);
  };

  MessagePort.prototype.postMessage = function (data, transfer) {
    var ports = transferPorts(transfer);
    var peer = this._peer;
    var copy;

    if (this._closed) {
      return;
    }
    if (this._proxy) {
      send({ t: 'port', k: this._key, data: data, ports: shipPorts(ports) });
      return;
    }
    if (this._shipped || !peer) {
      return;			/* neutered, or disentangled */
    }
    if (peer._shipped) {
      send({ t: 'port', k: peer._key, data: data, ports: shipPorts(ports) });
      return;
    }
    /* Both ends here: still a clone, and still a task. */
    try {
      copy = nat.clone(data);
    } catch (e) {
      throw new DOMException('The object could not be cloned.',
                             'DataCloneError');
    }
    queueTask(function () { peer._deliver(copy, ports); });
  };

  MessagePort.prototype.start = function () {
    var q, i;

    if (this._started) {
      return;
    }
    this._started = true;
    q = this._queue;
    this._queue = [];
    for (i = 0; i < q.length; i++) {
      fire(this, q[i]);
    }
  };

  MessagePort.prototype.close = function () {
    var peer = this._peer;
    var key = null;

    if (this._proxy) {
      key = this._key;
      delete proxies[key];
    } else if (peer && peer._shipped) {
      key = peer._key;
      delete shipped[key];
    }
    if (key !== null) {
      try { sendRaw({ t: 'pclose', k: key }); } catch (e) { }
    }
    if (peer) {
      peer._peer = null;
    }
    this._peer = null;
    this._closed = true;
    this._queue = [];
  };

  /* A listener starts the port, as the page-side ports do. The spec says
   * only `onmessage` does; being lenient costs nothing here and a port
   * nobody starts is a silent hang. */
  def(MessagePort.prototype, '_nswOnListen', function (type) {
    if (type === 'message') {
      this.start();
    }
  });

  Object.defineProperty(MessagePort.prototype, 'onmessage', {
    configurable: true, enumerable: true,
    get: function () { return this._onmessage; },
    set: function (fn) {
      this._onmessage = typeof fn === 'function' ? fn : null;
      if (this._onmessage) {
        this.start();
      }
    }
  });

  Object.defineProperty(MessagePort.prototype, 'onmessageerror', {
    configurable: true, enumerable: true, writable: true, value: null
  });

  function MessageChannel() {
    if (!(this instanceof MessageChannel)) {
      throw new TypeError("Failed to construct 'MessageChannel': Please " +
                          "use the 'new' operator");
    }
    var a = makePort();
    var b = makePort();

    a._peer = b;
    b._peer = a;
    Object.defineProperty(this, 'port1', { value: a, enumerable: true });
    Object.defineProperty(this, 'port2', { value: b, enumerable: true });
  }

  function portFor(key) {
    var p;

    if (key.charAt(0) === 'w') {
      p = shipped[key];
      return p ? p._peer : null;
    }
    return proxies[key] || null;
  }

  function closeKey(key) {
    var p;

    if (key.charAt(0) === 'w') {
      p = shipped[key];
      delete shipped[key];
      if (p && p._peer) {
        p._peer._peer = null;
      }
    } else {
      p = proxies[key];
      delete proxies[key];
      if (p) {
        p._closed = true;
      }
    }
  }

  /* ---- postMessage / close -------------------------------------------- */

  function postMessage(data, transfer) {
    send({ t: 'msg', data: data, ports: shipPorts(transferPorts(transfer)) });
  }

  var closing = false;

  function close() {
    if (closing) {
      return;
    }
    closing = true;
    try { sendRaw({ t: 'closed' }); } catch (e) { }
    nat.close();
  }

  /* ---- fetch ----------------------------------------------------------- */

  var fetchSeq = 0;
  var fetchPending = {};

  function Headers(init) {
    if (!(this instanceof Headers)) {
      throw new TypeError("Failed to construct 'Headers': Please use the " +
                          "'new' operator");
    }
    def(this, '_list', []);
    var self = this;
    var k, i;

    if (init == null) {
      return;
    }
    if (init instanceof Headers) {
      init.forEach(function (v, n) { self.append(n, v); });
    } else if (typeof init.length === 'number' || Array.isArray(init)) {
      for (i = 0; i < init.length; i++) {
        this.append(init[i][0], init[i][1]);
      }
    } else if (typeof init[Symbol.iterator] === 'function') {
      var it = init[Symbol.iterator](), s;

      while (!(s = it.next()).done) {
        this.append(s.value[0], s.value[1]);
      }
    } else {
      for (k in init) {
        if (hasOwn.call(init, k)) {
          this.append(k, init[k]);
        }
      }
    }
  }
  Headers.prototype.append = function (n, v) {
    this._list.push([String(n).toLowerCase(), String(v)]);
  };
  Headers.prototype.delete = function (n) {
    n = String(n).toLowerCase();
    for (var i = this._list.length - 1; i >= 0; i--) {
      if (this._list[i][0] === n) {
        this._list.splice(i, 1);
      }
    }
  };
  Headers.prototype.get = function (n) {
    var out = [];

    n = String(n).toLowerCase();
    for (var i = 0; i < this._list.length; i++) {
      if (this._list[i][0] === n) {
        out.push(this._list[i][1]);
      }
    }
    return out.length ? out.join(', ') : null;
  };
  Headers.prototype.has = function (n) {
    return this.get(n) !== null;
  };
  Headers.prototype.set = function (n, v) {
    this.delete(n);
    this.append(n, v);
  };
  Headers.prototype.forEach = function (fn, thisArg) {
    var seen = {}, names = [], i;

    for (i = 0; i < this._list.length; i++) {
      if (!seen['@' + this._list[i][0]]) {
        seen['@' + this._list[i][0]] = true;
        names.push(this._list[i][0]);
      }
    }
    names.sort();
    for (i = 0; i < names.length; i++) {
      fn.call(thisArg, this.get(names[i]), names[i], this);
    }
  };
  Headers.prototype.entries = function () {
    var out = [];

    this.forEach(function (v, n) { out.push([n, v]); });
    return out[Symbol.iterator]();
  };
  Headers.prototype.keys = function () {
    var out = [];

    this.forEach(function (v, n) { out.push(n); });
    return out[Symbol.iterator]();
  };
  Headers.prototype.values = function () {
    var out = [];

    this.forEach(function (v) { out.push(v); });
    return out[Symbol.iterator]();
  };
  Headers.prototype[Symbol.iterator] = Headers.prototype.entries;

  function toU8(v) {
    if (v instanceof Uint8Array) {
      return v;
    }
    if (v instanceof ArrayBuffer) {
      return new Uint8Array(v);
    }
    if (ArrayBuffer.isView(v)) {
      return new Uint8Array(v.buffer, v.byteOffset, v.byteLength);
    }
    return null;
  }

  /* A request body as the page's fetch() will take it. */
  function bodyOf(body) {
    var u8;

    if (body == null) {
      return null;
    }
    if (typeof body === 'string') {
      return body;
    }
    u8 = toU8(body);
    if (u8 !== null) {
      return u8.slice().buffer;
    }
    if (body instanceof URLSearchParams) {
      return body.toString();
    }
    return String(body);
  }

  function Body() { }
  Body.prototype._take = function () {
    if (this.bodyUsed) {
      return Promise.reject(new TypeError('body stream already read'));
    }
    this.bodyUsed = true;
    return Promise.resolve(this._body);
  };
  Body.prototype.arrayBuffer = function () {
    return this._take().then(function (b) {
      if (b == null) {
        return new ArrayBuffer(0);
      }
      if (typeof b === 'string') {
        return nat.utf8Encode(b).buffer;
      }
      return b.slice(0);
    });
  };
  Body.prototype.bytes = function () {
    return this.arrayBuffer().then(function (b) { return new Uint8Array(b); });
  };
  Body.prototype.text = function () {
    return this._take().then(function (b) {
      if (b == null) {
        return '';
      }
      if (typeof b === 'string') {
        return b;
      }
      return nat.utf8Decode(new Uint8Array(b), false);
    });
  };
  Body.prototype.json = function () {
    return this.text().then(function (t) { return JSON.parse(t); });
  };

  function Response(body, init) {
    init = init || {};
    this.status = init.status !== undefined ? init.status | 0 : 200;
    this.statusText = init.statusText !== undefined ?
      String(init.statusText) : '';
    this.ok = this.status >= 200 && this.status < 300;
    this.headers = new Headers(init.headers);
    this.url = init.url || '';
    this.redirected = !!init.redirected;
    this.type = init.type || 'basic';
    this.bodyUsed = false;
    def(this, '_body', bodyOf(body));
  }
  Response.prototype = Object.create(Body.prototype);
  def(Response.prototype, 'constructor', Response);
  Response.prototype.clone = function () {
    if (this.bodyUsed) {
      throw new TypeError('Response body is already used');
    }
    return new Response(this._body, {
      status: this.status, statusText: this.statusText,
      headers: this.headers, url: this.url, redirected: this.redirected,
      type: this.type
    });
  };
  Response.error = function () {
    var r = new Response(null, { status: 0, type: 'error' });

    r.ok = false;
    return r;
  };
  Response.json = function (data, init) {
    init = init || {};
    var h = new Headers(init.headers);

    if (!h.has('content-type')) {
      h.set('content-type', 'application/json');
    }
    return new Response(JSON.stringify(data), {
      status: init.status, statusText: init.statusText, headers: h
    });
  };

  function Request(input, init) {
    init = init || {};
    if (input instanceof Request) {
      this.url = input.url;
      this.method = input.method;
      this.headers = new Headers(input.headers);
      def(this, '_body', input._body);
      this.credentials = input.credentials;
      this.mode = input.mode;
      this.signal = input.signal;
    } else {
      this.url = resolve(String(input));
      this.method = 'GET';
      this.headers = new Headers();
      def(this, '_body', null);
      this.credentials = 'same-origin';
      this.mode = 'cors';
      this.signal = null;
    }
    if (init.method !== undefined) {
      this.method = String(init.method).toUpperCase();
    }
    if (init.headers !== undefined) {
      this.headers = new Headers(init.headers);
    }
    if (init.body !== undefined) {
      this._body = bodyOf(init.body);
    }
    if (init.credentials !== undefined) {
      this.credentials = String(init.credentials);
    }
    if (init.mode !== undefined) {
      this.mode = String(init.mode);
    }
    if (init.signal !== undefined) {
      this.signal = init.signal;
    }
    this.cache = init.cache || 'default';
    this.redirect = init.redirect || 'follow';
    this.referrer = 'about:client';
    this.bodyUsed = false;
  }
  Request.prototype = Object.create(Body.prototype);
  def(Request.prototype, 'constructor', Request);
  Request.prototype.clone = function () {
    return new Request(this);
  };

  function AbortSignal() {
    throw new TypeError('Illegal constructor');
  }
  inherit(AbortSignal, EventTarget);

  function makeSignal() {
    var s = Object.create(AbortSignal.prototype);

    s.aborted = false;
    s.reason = undefined;
    s.onabort = null;
    return s;
  }

  function abortSignal(s, reason) {
    if (s.aborted) {
      return;
    }
    s.aborted = true;
    s.reason = reason !== undefined ? reason :
      new DOMException('signal is aborted without reason', 'AbortError');
    fire(s, new Event('abort'));
  }
  AbortSignal.prototype.throwIfAborted = function () {
    if (this.aborted) {
      throw this.reason;
    }
  };
  AbortSignal.abort = function (reason) {
    var s = makeSignal();

    abortSignal(s, reason);
    return s;
  };
  AbortSignal.timeout = function (ms) {
    var s = makeSignal();

    setTimeout(function () {
      abortSignal(s, new DOMException('signal timed out', 'TimeoutError'));
    }, ms);
    return s;
  };
  AbortSignal.any = function (signals) {
    var s = makeSignal();

    Array.prototype.forEach.call(signals, function (o) {
      if (o.aborted) {
        abortSignal(s, o.reason);
      } else {
        o.addEventListener('abort', function () { abortSignal(s, o.reason); });
      }
    });
    return s;
  };

  function AbortController() {
    this.signal = makeSignal();
  }
  AbortController.prototype.abort = function (reason) {
    abortSignal(this.signal, reason);
  };

  function headerPairs(h) {
    var out = [];

    h.forEach(function (v, n) { out.push([n, v]); });
    return out;
  }

  function fetch(input, init) {
    var req;

    try {
      req = new Request(input, init);
    } catch (e) {
      return Promise.reject(e);
    }
    return new Promise(function (resolveP, rejectP) {
      var id = ++fetchSeq;
      var sig = req.signal;

      if (sig && sig.aborted) {
        rejectP(sig.reason);
        return;
      }
      fetchPending[id] = { resolve: resolveP, reject: rejectP };
      if (sig && typeof sig.addEventListener === 'function') {
        sig.addEventListener('abort', function () {
          if (fetchPending[id]) {
            delete fetchPending[id];
            rejectP(sig.reason);
          }
        });
      }
      try {
        send({ t: 'fetch', id: id, url: req.url, method: req.method,
               headers: headerPairs(req.headers), body: req._body,
               credentials: req.credentials, mode: req.mode,
               redirect: req.redirect });
      } catch (e) {
        delete fetchPending[id];
        rejectP(e);
      }
    });
  }

  function responseOf(env) {
    return new Response(env.body || null, {
      status: env.status, statusText: env.statusText,
      headers: env.headers || [], url: env.url || '',
      redirected: env.redirected
    });
  }

  function fetchAnswered(env) {
    var p = fetchPending[env.id];

    if (!p) {
      return;
    }
    delete fetchPending[env.id];
    if (env.error !== undefined) {
      p.reject(new TypeError('Failed to fetch' +
                             (env.error ? ' (' + env.error + ')' : '')));
      return;
    }
    p.resolve(responseOf(env));
  }

  /* The blocking form: sync XHR and importScripts(). */
  function fetchSync(url, method, headers, body, timeout) {
    var env = nat.requestSync({
      t: 'fetch', id: 0, sync: 1, url: url, method: method || 'GET',
      headers: headers || [], body: body === undefined ? null : body,
      credentials: 'same-origin', mode: 'cors', redirect: 'follow'
    }, timeout || 30000);

    if (!env || env.error !== undefined) {
      return null;
    }
    return env;
  }

  /* ---- XMLHttpRequest -------------------------------------------------- */

  function XMLHttpRequest() {
    this.readyState = 0;
    this.status = 0;
    this.statusText = '';
    this.response = null;
    this.responseText = '';
    this.responseURL = '';
    this.responseType = '';
    this.timeout = 0;
    this.withCredentials = false;
    this.upload = new EventTarget();
    this.onreadystatechange = null;
    this.onload = null;
    this.onerror = null;
    this.onloadend = null;
    this.onloadstart = null;
    this.onprogress = null;
    this.onabort = null;
    this.ontimeout = null;
    def(this, '_method', 'GET');
    def(this, '_url', '');
    def(this, '_async', true);
    def(this, '_headers', []);
    def(this, '_resHeaders', []);
    def(this, '_gen', 0);
    def(this, '_mime', null);
  }
  inherit(XMLHttpRequest, EventTarget);
  XMLHttpRequest.UNSENT = 0;
  XMLHttpRequest.OPENED = 1;
  XMLHttpRequest.HEADERS_RECEIVED = 2;
  XMLHttpRequest.LOADING = 3;
  XMLHttpRequest.DONE = 4;

  XMLHttpRequest.prototype.open = function (method, url, async) {
    this._method = String(method).toUpperCase();
    this._url = resolve(String(url));
    this._async = async === undefined ? true : !!async;
    this._headers = [];
    this._gen++;
    this.readyState = 1;
    this.status = 0;
    this.response = null;
    this.responseText = '';
    fire(this, new Event('readystatechange'));
  };
  XMLHttpRequest.prototype.setRequestHeader = function (n, v) {
    this._headers.push([String(n), String(v)]);
  };
  XMLHttpRequest.prototype.overrideMimeType = function (m) {
    this._mime = String(m);
  };
  XMLHttpRequest.prototype.getResponseHeader = function (n) {
    var out = [], i;

    n = String(n).toLowerCase();
    for (i = 0; i < this._resHeaders.length; i++) {
      if (String(this._resHeaders[i][0]).toLowerCase() === n) {
        out.push(this._resHeaders[i][1]);
      }
    }
    return out.length ? out.join(', ') : null;
  };
  XMLHttpRequest.prototype.getAllResponseHeaders = function () {
    return this._resHeaders.map(function (h) {
      return String(h[0]).toLowerCase() + ': ' + h[1];
    }).join('\r\n') + (this._resHeaders.length ? '\r\n' : '');
  };
  XMLHttpRequest.prototype.abort = function () {
    this._gen++;
    if (this.readyState > 0 && this.readyState < 4) {
      this.readyState = 4;
      fire(this, new Event('readystatechange'));
      fire(this, new Event('abort'));
      fire(this, new Event('loadend'));
    }
    this.readyState = 0;
  };

  function xhrFinish(xhr, env) {
    var bytes, type = xhr.responseType;

    if (!env || env.error !== undefined) {
      xhr.readyState = 4;
      xhr.status = 0;
      fire(xhr, new Event('readystatechange'));
      fire(xhr, new Event('error'));
      fire(xhr, new Event('loadend'));
      return;
    }
    xhr.status = env.status | 0;
    xhr.statusText = env.statusText || '';
    xhr.responseURL = env.url || xhr._url;
    xhr._resHeaders = env.headers || [];
    bytes = env.body ? new Uint8Array(env.body) : new Uint8Array(0);
    if (type === 'arraybuffer') {
      xhr.response = bytes.slice().buffer;
    } else {
      var text = nat.utf8Decode(bytes, false);

      if (type === '' || type === 'text') {
        xhr.responseText = text;
        xhr.response = text;
      } else if (type === 'json') {
        try { xhr.response = JSON.parse(text); } catch (e) {
          xhr.response = null;
        }
      } else {
        xhr.response = text;
      }
    }
    xhr.readyState = 2;
    fire(xhr, new Event('readystatechange'));
    xhr.readyState = 3;
    fire(xhr, new Event('readystatechange'));
    xhr.readyState = 4;
    fire(xhr, new Event('readystatechange'));
    fire(xhr, new Event('load'));
    fire(xhr, new Event('loadend'));
  }

  XMLHttpRequest.prototype.send = function (body) {
    var xhr = this;
    var gen = this._gen;

    if (this.readyState !== 1) {
      throw new DOMException("Failed to execute 'send' on " +
                             "'XMLHttpRequest': The object's state must " +
                             'be OPENED.', 'InvalidStateError');
    }
    body = (this._method === 'GET' || this._method === 'HEAD') ? null :
      bodyOf(body);

    if (!this._async) {
      xhrFinish(this, fetchSync(this._url, this._method, this._headers, body,
                                this.timeout || 30000));
      return;
    }

    fire(this, new Event('loadstart'));
    var id = ++fetchSeq;

    fetchPending[id] = {
      resolve: function (res) {
        if (xhr._gen === gen) {
          xhrFinish(xhr, { status: res.status, statusText: res.statusText,
                           url: res.url, headers: headerPairs(res.headers),
                           body: res._body });
        }
      },
      reject: function () {
        if (xhr._gen === gen) {
          xhrFinish(xhr, null);
        }
      }
    };
    try {
      send({ t: 'fetch', id: id, url: this._url, method: this._method,
             headers: this._headers, body: body,
             credentials: this.withCredentials ? 'include' : 'same-origin',
             mode: 'cors', redirect: 'follow' });
    } catch (e) {
      delete fetchPending[id];
      queueTask(function () { xhrFinish(xhr, null); });
    }
  };

  /* ---- URL ------------------------------------------------------------- */

  var SPECIAL = { 'ftp:': '21', 'file:': '', 'http:': '80',
                  'https:': '443', 'ws:': '80', 'wss:': '443' };

  function pctEncode(s, re) {
    return s.replace(re, function (c) {
      try {
        return encodeURIComponent(c);
      } catch (e) {
        return '%EF%BF%BD';
      }
    });
  }

  var PATH_RE = /[\ud800-\udbff][\udc00-\udfff]|[\u0000- "<>`{}\u007f-\uffff]/g;
  var QUERY_RE = /[\ud800-\udbff][\udc00-\udfff]|[\u0000- "#<>\u007f-\uffff]/g;
  var SQUERY_RE = /[\ud800-\udbff][\udc00-\udfff]|[\u0000- "#'<>\u007f-\uffff]/g;
  var FRAG_RE = /[\ud800-\udbff][\udc00-\udfff]|[\u0000- "<>`\u007f-\uffff]/g;
  var USER_RE = /[\ud800-\udbff][\udc00-\udfff]|[\u0000- "#<>?`{}\/:;=@\[\\\]^|\u007f-\uffff]/g;

  function normPath(path) {
    var segs = path.split('/');
    var out = [];
    var i, s, ls, last;

    for (i = 0; i < segs.length; i++) {
      s = segs[i];
      ls = s.toLowerCase();
      last = i === segs.length - 1;
      if (s === '..' || ls === '%2e%2e' || ls === '.%2e' || ls === '%2e.') {
        if (out.length > 1) {
          out.pop();
        }
        if (last) {
          out.push('');
        }
      } else if (s === '.' || ls === '%2e') {
        if (last) {
          out.push('');
        }
      } else {
        out.push(s);
      }
    }
    return out.join('/');
  }

  function splitTail(s) {
    var frag = null, query = null, i;

    i = s.indexOf('#');
    if (i >= 0) {
      frag = s.slice(i + 1);
      s = s.slice(0, i);
    }
    i = s.indexOf('?');
    if (i >= 0) {
      query = s.slice(i + 1);
      s = s.slice(0, i);
    }
    return [s, query, frag];
  }

  function encQuery(q, special) {
    return q === null ? null : pctEncode(q, special ? SQUERY_RE : QUERY_RE);
  }

  function encFrag(f) {
    return f === null ? null : pctEncode(f, FRAG_RE);
  }

  function withAuthority(proto, rest) {
    var special = hasOwn.call(SPECIAL, proto);
    var parts = splitTail(rest);
    var hp = parts[0];
    var i = hp.indexOf('/');
    var auth = i < 0 ? hp : hp.slice(0, i);
    var path = i < 0 ? '' : hp.slice(i);
    var at = auth.lastIndexOf('@');
    var user = '', pass = '', host, port, m, c;

    if (at >= 0) {
      var cred = auth.slice(0, at);

      auth = auth.slice(at + 1);
      c = cred.indexOf(':');
      user = c < 0 ? cred : cred.slice(0, c);
      pass = c < 0 ? '' : cred.slice(c + 1);
    }
    m = /^(\[[^\]]*\]|[^:]*)(?::(\d*))?$/.exec(auth);
    if (m === null) {
      return null;
    }
    host = m[1];
    port = m[2] || '';
    if (special) {
      try { host = decodeURIComponent(host); } catch (e) { }
      host = host.toLowerCase();
      if (host === '' && proto !== 'file:') {
        return null;
      }
      if (/[\u0000\t\n\r #%\/:<>?@\[\\\]^|]/.test(host.replace(/^\[.*\]$/, 'x'))) {
        return null;
      }
    }
    if (port !== '') {
      port = String(parseInt(port, 10));
      if (+port > 65535) {
        return null;
      }
      if (SPECIAL[proto] === port) {
        port = '';
      }
    }
    if (path === '' && special) {
      path = '/';
    }
    return {
      protocol: proto, username: pctEncode(user, USER_RE),
      password: pctEncode(pass, USER_RE), hostname: host, port: port,
      path: special || path ? normPath(pctEncode(path, PATH_RE)) : '',
      query: encQuery(parts[1], special), fragment: encFrag(parts[2]),
      opaque: false
    };
  }

  function copyRec(b) {
    return {
      protocol: b.protocol, username: b.username, password: b.password,
      hostname: b.hostname, port: b.port, path: b.path, query: b.query,
      fragment: b.fragment, opaque: b.opaque
    };
  }

  function relativeTo(base, s) {
    var special = hasOwn.call(SPECIAL, base.protocol);
    var parts, path, r, dir;

    if (special) {
      s = s.replace(/\\/g, '/');
    }
    if (s.slice(0, 2) === '//') {
      return withAuthority(base.protocol,
                           special ? s.replace(/^\/+/, '') : s.slice(2));
    }
    parts = splitTail(s);
    path = parts[0];
    r = copyRec(base);
    r.fragment = encFrag(parts[2]);
    if (path === '') {
      if (parts[1] !== null) {
        r.query = encQuery(parts[1], special);
      }
      return r;
    }
    r.query = encQuery(parts[1], special);
    if (path.charAt(0) === '/') {
      r.path = normPath(pctEncode(path, PATH_RE));
    } else {
      dir = base.path.slice(0, base.path.lastIndexOf('/') + 1);
      if (dir === '') {
        dir = '/';
      }
      r.path = normPath(pctEncode(dir + path, PATH_RE));
    }
    return r;
  }

  function parseURL(input, base) {
    var s = String(input).replace(/^[\u0000- ]+|[\u0000- ]+$/g, '')
      .replace(/[\t\n\r]/g, '');
    var m = /^([a-zA-Z][a-zA-Z0-9+.\-]*):/.exec(s);
    var proto, rest, parts;

    if (m) {
      proto = m[1].toLowerCase() + ':';
      rest = s.slice(m[0].length);
      if (hasOwn.call(SPECIAL, proto)) {
        rest = rest.replace(/\\/g, '/');
        if (base && base.protocol === proto && rest.charAt(0) !== '/') {
          return relativeTo(base, rest);
        }
        if (proto === 'file:') {
          if (/^\/\/[^\/]/.test(rest)) {
            return withAuthority(proto, rest.slice(2));
          }
          return withAuthority(proto, rest.replace(/^\/*/, '/')
                               .replace(/^\/\//, '/') === rest ?
                               rest : '/' + rest.replace(/^\/*/, ''));
        }
        return withAuthority(proto, rest.replace(/^\/*/, ''));
      }
      if (rest.slice(0, 2) === '//') {
        return withAuthority(proto, rest.slice(2));
      }
      parts = splitTail(rest);
      if (parts[0].charAt(0) === '/') {
        return {
          protocol: proto, username: '', password: '', hostname: null,
          port: '', path: normPath(pctEncode(parts[0], PATH_RE)),
          query: encQuery(parts[1], false), fragment: encFrag(parts[2]),
          opaque: false
        };
      }
      return {
        protocol: proto, username: '', password: '', hostname: null,
        port: '', path: parts[0], query: encQuery(parts[1], false),
        fragment: encFrag(parts[2]), opaque: true
      };
    }
    if (!base) {
      return null;
    }
    if (base.opaque) {
      if (s.charAt(0) === '#') {
        var r = copyRec(base);

        r.fragment = encFrag(s.slice(1));
        return r;
      }
      return null;
    }
    return relativeTo(base, s);
  }

  function hrefOf(r) {
    var s = r.protocol;

    if (r.hostname !== null) {
      s += '//';
      if (r.username !== '' || r.password !== '') {
        s += r.username + (r.password !== '' ? ':' + r.password : '') + '@';
      }
      s += r.hostname + (r.port !== '' ? ':' + r.port : '');
    } else if (!r.opaque && r.path.slice(0, 2) === '//') {
      s += '/.';
    }
    s += r.path;
    if (r.query !== null) {
      s += '?' + r.query;
    }
    if (r.fragment !== null) {
      s += '#' + r.fragment;
    }
    return s;
  }

  function URL(url, base) {
    var b = null, r;

    if (!(this instanceof URL)) {
      throw new TypeError("Failed to construct 'URL': Please use the " +
                          "'new' operator");
    }
    if (base !== undefined) {
      b = parseURL(String(base), null);
      if (b === null) {
        throw new TypeError("Failed to construct 'URL': Invalid base URL");
      }
    }
    r = parseURL(String(url), b);
    if (r === null) {
      throw new TypeError("Failed to construct 'URL': Invalid URL");
    }
    def(this, '_r', r);
    def(this, '_sp', null);
  }

  URL.canParse = function (url, base) {
    try {
      new URL(url, base);
      return true;
    } catch (e) {
      return false;
    }
  };
  URL.parse = function (url, base) {
    try {
      return new URL(url, base);
    } catch (e) {
      return null;
    }
  };

  function urlAccessor(name, get, set) {
    Object.defineProperty(URL.prototype, name, {
      configurable: true, enumerable: true, get: get,
      set: set || function () { }
    });
  }

  urlAccessor('href', function () { return hrefOf(this._r); },
              function (v) {
                var r = parseURL(String(v), null);

                if (r === null) {
                  throw new TypeError("Failed to set the 'href' property " +
                                      "on 'URL': Invalid URL");
                }
                this._r = r;
                if (this._sp) {
                  this._sp._reset(r.query);
                }
              });
  urlAccessor('origin', function () {
    var r = this._r;

    if (r.protocol === 'blob:') {
      try {
        return new URL(r.path).origin;
      } catch (e) {
        return 'null';
      }
    }
    if (!hasOwn.call(SPECIAL, r.protocol) || r.protocol === 'file:') {
      return 'null';
    }
    return r.protocol + '//' + r.hostname + (r.port ? ':' + r.port : '');
  });
  urlAccessor('protocol', function () { return this._r.protocol; },
              function (v) {
                var p = String(v).replace(/:.*$/, '').toLowerCase() + ':';

                if (hasOwn.call(SPECIAL, p) ===
                    hasOwn.call(SPECIAL, this._r.protocol)) {
                  this._r.protocol = p;
                  if (SPECIAL[p] === this._r.port) {
                    this._r.port = '';
                  }
                }
              });
  urlAccessor('username', function () { return this._r.username; },
              function (v) { this._r.username = pctEncode(String(v), USER_RE); });
  urlAccessor('password', function () { return this._r.password; },
              function (v) { this._r.password = pctEncode(String(v), USER_RE); });
  urlAccessor('host', function () {
    var r = this._r;

    return r.hostname === null ? '' :
      r.hostname + (r.port !== '' ? ':' + r.port : '');
  }, function (v) {
    var m = /^([^:\/?#]*)(?::(\d*))?/.exec(String(v));

    if (m && m[1] && !this._r.opaque) {
      this._r.hostname = m[1].toLowerCase();
      if (m[2] !== undefined) {
        this._r.port = SPECIAL[this._r.protocol] === m[2] ? '' : m[2];
      }
    }
  });
  urlAccessor('hostname', function () {
    return this._r.hostname === null ? '' : this._r.hostname;
  }, function (v) {
    if (!this._r.opaque && String(v) !== '') {
      this._r.hostname = String(v).toLowerCase();
    }
  });
  urlAccessor('port', function () { return this._r.port; },
              function (v) {
                var p = String(v).replace(/\D.*$/, '');

                if (p === '' || +p <= 65535) {
                  p = p === '' ? '' : String(+p);
                  this._r.port = SPECIAL[this._r.protocol] === p ? '' : p;
                }
              });
  urlAccessor('pathname', function () { return this._r.path; },
              function (v) {
                if (this._r.opaque) {
                  return;
                }
                v = String(v);
                if (hasOwn.call(SPECIAL, this._r.protocol)) {
                  v = v.replace(/\\/g, '/');
                }
                if (v.charAt(0) !== '/') {
                  v = '/' + v;
                }
                this._r.path = normPath(pctEncode(v, PATH_RE));
              });
  urlAccessor('search', function () {
    var q = this._r.query;

    return q === null || q === '' ? '' : '?' + q;
  }, function (v) {
    v = String(v);
    if (v.charAt(0) === '?') {
      v = v.slice(1);
    }
    this._r.query = v === '' ? null :
      encQuery(v, hasOwn.call(SPECIAL, this._r.protocol));
    if (this._sp) {
      this._sp._reset(this._r.query);
    }
  });
  urlAccessor('hash', function () {
    var f = this._r.fragment;

    return f === null || f === '' ? '' : '#' + f;
  }, function (v) {
    v = String(v);
    if (v.charAt(0) === '#') {
      v = v.slice(1);
    }
    this._r.fragment = v === '' ? null : encFrag(v);
  });
  urlAccessor('searchParams', function () {
    var self = this;

    if (!this._sp) {
      this._sp = new URLSearchParams(this._r.query || '');
      def(this._sp, '_url', function (q) {
        self._r.query = q === '' ? null : q;
      });
    }
    return this._sp;
  });
  URL.prototype.toString = function () {
    return this.href;
  };
  URL.prototype.toJSON = function () {
    return this.href;
  };

  function formDecode(s) {
    s = s.replace(/\+/g, ' ');
    try {
      return decodeURIComponent(s);
    } catch (e) {
      return s.replace(/%([0-9a-fA-F]{2})/g, function (m, h) {
        return String.fromCharCode(parseInt(h, 16));
      });
    }
  }

  function formEncode(s) {
    return pctEncode(String(s), /[\ud800-\udbff][\udc00-\udfff]|[^*\-._0-9A-Za-z ]/g)
      .replace(/ /g, '+');
  }

  function URLSearchParams(init) {
    var i, k;

    if (!(this instanceof URLSearchParams)) {
      throw new TypeError("Failed to construct 'URLSearchParams': Please " +
                          "use the 'new' operator");
    }
    def(this, '_list', []);
    def(this, '_url', null);
    if (init == null) {
      return;
    }
    if (typeof init === 'object') {
      if (init instanceof URLSearchParams) {
        this._list = init._list.map(function (p) { return p.slice(); });
      } else if (typeof init[Symbol.iterator] === 'function') {
        var it = init[Symbol.iterator](), s;

        while (!(s = it.next()).done) {
          this._list.push([String(s.value[0]), String(s.value[1])]);
        }
      } else {
        for (k in init) {
          if (hasOwn.call(init, k)) {
            this._list.push([k, String(init[k])]);
          }
        }
      }
      return;
    }
    this._reset(String(init));
  }
  URLSearchParams.prototype._reset = function (q) {
    var parts, i, p, eq;

    this._list = [];
    q = q == null ? '' : String(q);
    if (q.charAt(0) === '?') {
      q = q.slice(1);
    }
    if (q === '') {
      return;
    }
    parts = q.split('&');
    for (i = 0; i < parts.length; i++) {
      p = parts[i];
      if (p === '') {
        continue;
      }
      eq = p.indexOf('=');
      this._list.push(eq < 0 ? [formDecode(p), ''] :
                      [formDecode(p.slice(0, eq)), formDecode(p.slice(eq + 1))]);
    }
  };
  URLSearchParams.prototype._update = function () {
    if (this._url) {
      this._url(this.toString());
    }
  };
  URLSearchParams.prototype.append = function (n, v) {
    this._list.push([String(n), String(v)]);
    this._update();
  };
  URLSearchParams.prototype.delete = function (n, v) {
    n = String(n);
    this._list = this._list.filter(function (p) {
      return !(p[0] === n && (v === undefined || p[1] === String(v)));
    });
    this._update();
  };
  URLSearchParams.prototype.get = function (n) {
    n = String(n);
    for (var i = 0; i < this._list.length; i++) {
      if (this._list[i][0] === n) {
        return this._list[i][1];
      }
    }
    return null;
  };
  URLSearchParams.prototype.getAll = function (n) {
    n = String(n);
    return this._list.filter(function (p) { return p[0] === n; })
      .map(function (p) { return p[1]; });
  };
  URLSearchParams.prototype.has = function (n, v) {
    n = String(n);
    return this._list.some(function (p) {
      return p[0] === n && (v === undefined || p[1] === String(v));
    });
  };
  URLSearchParams.prototype.set = function (n, v) {
    var found = false;

    n = String(n);
    v = String(v);
    this._list = this._list.filter(function (p) {
      if (p[0] !== n) {
        return true;
      }
      if (found) {
        return false;
      }
      found = true;
      p[1] = v;
      return true;
    });
    if (!found) {
      this._list.push([n, v]);
    }
    this._update();
  };
  URLSearchParams.prototype.sort = function () {
    var indexed = this._list.map(function (p, i) { return [p, i]; });

    indexed.sort(function (a, b) {
      return a[0][0] < b[0][0] ? -1 : a[0][0] > b[0][0] ? 1 : a[1] - b[1];
    });
    this._list = indexed.map(function (x) { return x[0]; });
    this._update();
  };
  URLSearchParams.prototype.forEach = function (fn, thisArg) {
    var list = this._list.slice();

    for (var i = 0; i < list.length; i++) {
      fn.call(thisArg, list[i][1], list[i][0], this);
    }
  };
  URLSearchParams.prototype.entries = function () {
    return this._list.map(function (p) { return [p[0], p[1]]; })[Symbol.iterator]();
  };
  URLSearchParams.prototype.keys = function () {
    return this._list.map(function (p) { return p[0]; })[Symbol.iterator]();
  };
  URLSearchParams.prototype.values = function () {
    return this._list.map(function (p) { return p[1]; })[Symbol.iterator]();
  };
  URLSearchParams.prototype[Symbol.iterator] =
    URLSearchParams.prototype.entries;
  Object.defineProperty(URLSearchParams.prototype, 'size', {
    configurable: true, get: function () { return this._list.length; }
  });
  URLSearchParams.prototype.toString = function () {
    return this._list.map(function (p) {
      return formEncode(p[0]) + '=' + formEncode(p[1]);
    }).join('&');
  };

  /* ---- TextEncoder / TextDecoder -------------------------------------- */

  function TextEncoder() {
    if (!(this instanceof TextEncoder)) {
      throw new TypeError("Failed to construct 'TextEncoder': Please use " +
                          "the 'new' operator");
    }
  }
  Object.defineProperty(TextEncoder.prototype, 'encoding', {
    configurable: true, get: function () { return 'utf-8'; }
  });
  TextEncoder.prototype.encode = function (s) {
    s = s === undefined ? '' : String(s);
    if (typeof s.toWellFormed === 'function') {
      s = s.toWellFormed();
    }
    return nat.utf8Encode(s);
  };
  TextEncoder.prototype.encodeInto = function (s, dest) {
    var bytes = this.encode(s);
    var n = Math.min(bytes.length, dest.length);
    var read = 0, i, c;

    /* Never split a sequence: back off to the last whole character. */
    while (n > 0 && n < bytes.length && (bytes[n] & 0xc0) === 0x80) {
      n--;
    }
    dest.set(bytes.subarray(0, n));
    for (i = 0; i < n; i++) {
      c = bytes[i];
      if ((c & 0xc0) !== 0x80) {
        read += c >= 0xf0 ? 2 : 1;
      }
    }
    return { read: read, written: n };
  };

  var DECODERS = {
    'utf-8': 'utf-8', 'utf8': 'utf-8', 'unicode-1-1-utf-8': 'utf-8',
    'utf-16le': 'utf-16le', 'utf-16': 'utf-16le',
    'iso-8859-1': 'windows-1252', 'latin1': 'windows-1252',
    'ascii': 'windows-1252', 'us-ascii': 'windows-1252',
    'windows-1252': 'windows-1252', 'l1': 'windows-1252'
  };

  function TextDecoder(label, opts) {
    var enc;

    if (!(this instanceof TextDecoder)) {
      throw new TypeError("Failed to construct 'TextDecoder': Please use " +
                          "the 'new' operator");
    }
    label = label === undefined ? 'utf-8' : String(label).trim().toLowerCase();
    enc = DECODERS[label];
    if (!enc) {
      throw new RangeError("Failed to construct 'TextDecoder': The " +
                           "encoding label provided ('" + label +
                           "') is invalid.");
    }
    def(this, '_enc', enc);
    def(this, '_fatal', !!(opts && opts.fatal));
    def(this, '_ignoreBOM', !!(opts && opts.ignoreBOM));
    def(this, '_pending', null);
    def(this, '_bomSeen', false);
  }
  Object.defineProperty(TextDecoder.prototype, 'encoding', {
    configurable: true, get: function () { return this._enc; }
  });
  Object.defineProperty(TextDecoder.prototype, 'fatal', {
    configurable: true, get: function () { return this._fatal; }
  });
  Object.defineProperty(TextDecoder.prototype, 'ignoreBOM', {
    configurable: true, get: function () { return this._ignoreBOM; }
  });
  TextDecoder.prototype.decode = function (input, opts) {
    var stream = !!(opts && opts.stream);
    var u8 = input === undefined ? new Uint8Array(0) : toU8(input);
    var bytes, keep, i, s, out;

    if (u8 === null) {
      throw new TypeError("Failed to execute 'decode' on 'TextDecoder': " +
                          'parameter 1 is not of type ArrayBuffer or ' +
                          'ArrayBufferView');
    }
    if (this._pending) {
      bytes = new Uint8Array(this._pending.length + u8.length);
      bytes.set(this._pending, 0);
      bytes.set(u8, this._pending.length);
      this._pending = null;
    } else {
      bytes = u8;
    }

    if (this._enc === 'utf-8') {
      if (stream) {
        /* Hold back an incomplete trailing sequence for the next call. */
        keep = 0;
        for (i = bytes.length - 1; i >= 0 && i >= bytes.length - 4; i--) {
          var c = bytes[i];

          if ((c & 0xc0) === 0x80) {
            continue;
          }
          var need = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;

          if (bytes.length - i < need) {
            keep = bytes.length - i;
          }
          break;
        }
        if (keep) {
          this._pending = bytes.slice(bytes.length - keep);
          bytes = bytes.subarray(0, bytes.length - keep);
        }
      }
      if (!this._ignoreBOM && !this._bomSeen && bytes.length >= 3 &&
          bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) {
        bytes = bytes.subarray(3);
      }
      if (bytes.length) {
        this._bomSeen = true;
      }
      out = nat.utf8Decode(bytes, this._fatal);
    } else if (this._enc === 'utf-16le') {
      var n = bytes.length & ~1;

      if (stream && n !== bytes.length) {
        this._pending = bytes.slice(n);
      }
      s = [];
      for (i = 0; i < n; i += 2) {
        s.push(String.fromCharCode(bytes[i] | (bytes[i + 1] << 8)));
      }
      out = s.join('');
      if (!this._ignoreBOM && !this._bomSeen &&
          out.charCodeAt(0) === 0xfeff) {
        out = out.slice(1);
      }
      if (n) {
        this._bomSeen = true;
      }
    } else {
      s = [];
      for (i = 0; i < bytes.length; i += 8192) {
        s.push(String.fromCharCode.apply(null,
                                         bytes.subarray(i, i + 8192)));
      }
      out = s.join('');
    }
    if (!stream) {
      this._bomSeen = false;
      this._pending = null;
    }
    return out;
  };

  /* ---- crypto ---------------------------------------------------------- */

  var DIGESTS = { 'sha-1': 'SHA-1', 'sha-256': 'SHA-256',
                  'sha-384': 'SHA-384', 'sha-512': 'SHA-512' };

  function notSupported(what) {
    return function () {
      return Promise.reject(new DOMException(
        'SubtleCrypto.' + what + ' is not available in a worker here',
        'NotSupportedError'));
    };
  }

  var subtle = {
    digest: function (alg, data) {
      var name = typeof alg === 'string' ? alg : alg && alg.name;
      var norm = DIGESTS[String(name).toLowerCase()];
      var u8 = toU8(data);

      if (!norm) {
        return Promise.reject(new DOMException('Unrecognized algorithm name',
                                               'NotSupportedError'));
      }
      if (u8 === null) {
        return Promise.reject(new TypeError('data is not a BufferSource'));
      }
      return new Promise(function (resolveP) {
        resolveP(nat.digest(norm, u8));
      });
    }
  };
  ['encrypt', 'decrypt', 'sign', 'verify', 'generateKey', 'deriveKey',
   'deriveBits', 'importKey', 'exportKey', 'wrapKey', 'unwrapKey'
  ].forEach(function (m) { subtle[m] = notSupported(m); });

  var crypto = {
    subtle: subtle,
    getRandomValues: function (ta) {
      var u8;

      if (!ArrayBuffer.isView(ta) || ta instanceof Float32Array ||
          ta instanceof Float64Array || ta instanceof DataView) {
        throw new DOMException("Failed to execute 'getRandomValues' on " +
                               "'Crypto': The provided ArrayBufferView is " +
                               'of an unsupported type.',
                               'TypeMismatchError');
      }
      if (ta.byteLength > 65536) {
        throw new DOMException("Failed to execute 'getRandomValues' on " +
                               "'Crypto': The ArrayBufferView's byte " +
                               'length (' + ta.byteLength + ') exceeds ' +
                               'the number of bytes of entropy available ' +
                               'via this API (65536).', 'QuotaExceededError');
      }
      u8 = new Uint8Array(ta.buffer, ta.byteOffset, ta.byteLength);
      nat.random(u8);
      return ta;
    },
    randomUUID: function () {
      var b = new Uint8Array(16), h = [], i;

      nat.random(b);
      b[6] = (b[6] & 0x0f) | 0x40;
      b[8] = (b[8] & 0x3f) | 0x80;
      for (i = 0; i < 16; i++) {
        h.push((b[i] + 0x100).toString(16).slice(1));
      }
      return h.slice(0, 4).join('') + '-' + h.slice(4, 6).join('') + '-' +
        h.slice(6, 8).join('') + '-' + h.slice(8, 10).join('') + '-' +
        h.slice(10).join('');
    }
  };

  /* ---- console --------------------------------------------------------- */

  function fmt(args) {
    var out = [], i, v;

    for (i = 0; i < args.length; i++) {
      v = args[i];
      if (typeof v === 'string') {
        out.push(v);
      } else if (v instanceof Error) {
        out.push(describe(v));
      } else {
        try {
          out.push(typeof v === 'object' && v !== null ?
                   JSON.stringify(v).slice(0, 200) : String(v));
        } catch (e) {
          out.push(String(v));
        }
      }
    }
    return out.join(' ');
  }

  var counts = {}, timersC = {};
  var console = {};

  ['log', 'info', 'warn', 'error', 'debug', 'trace', 'dir', 'dirxml',
   'table', 'group', 'groupCollapsed'].forEach(function (lvl) {
    console[lvl] = function () {
      log('console.' + lvl + ': ' + fmt(arguments));
    };
  });
  console.groupEnd = function () { };
  console.clear = function () { };
  console.assert = function (c) {
    if (!c) {
      log('console.assert: ' + fmt(slice.call(arguments, 1)));
    }
  };
  console.count = function (l) {
    l = l === undefined ? 'default' : String(l);
    counts[l] = (counts[l] || 0) + 1;
    log('console.count: ' + l + ': ' + counts[l]);
  };
  console.countReset = function (l) {
    delete counts[l === undefined ? 'default' : String(l)];
  };
  console.time = function (l) {
    timersC[l === undefined ? 'default' : String(l)] = nat.now();
  };
  console.timeLog = console.timeEnd = function (l) {
    l = l === undefined ? 'default' : String(l);
    if (timersC[l] !== undefined) {
      log('console.time: ' + l + ': ' + (nat.now() - timersC[l]) + ' ms');
    }
  };

  /* ---- the global scope ------------------------------------------------ */

  function WorkerGlobalScope() {
    throw new TypeError('Illegal constructor');
  }
  inherit(WorkerGlobalScope, EventTarget);

  function DedicatedWorkerGlobalScope() {
    throw new TypeError('Illegal constructor');
  }
  inherit(DedicatedWorkerGlobalScope, WorkerGlobalScope);

  var selfUrl = '';
  var timeOrigin = nat.now();
  var inlined = {};
  var locationRec = null;

  function resolve(u) {
    try {
      return new URL(u, selfUrl || undefined).href;
    } catch (e) {
      return String(u);
    }
  }

  function WorkerLocation() {
    throw new TypeError('Illegal constructor');
  }
  ['href', 'origin', 'protocol', 'host', 'hostname', 'port', 'pathname',
   'search', 'hash'].forEach(function (k) {
    Object.defineProperty(WorkerLocation.prototype, k, {
      configurable: true, enumerable: true,
      get: function () { return locationRec ? locationRec[k] : ''; }
    });
  });
  WorkerLocation.prototype.toString = function () {
    return this.href;
  };

  function WorkerNavigator() {
    throw new TypeError('Illegal constructor');
  }

  var location = Object.create(WorkerLocation.prototype);
  var navigator = Object.create(WorkerNavigator.prototype);

  function importScripts() {
    var i, url, env, text;

    for (i = 0; i < arguments.length; i++) {
      url = resolve(String(arguments[i]));
      if (hasOwn.call(inlined, '@' + url)) {
        continue;		/* already evaluated ahead of the body */
      }
      env = fetchSync(url, 'GET', [], null, 30000);
      if (env === null || env.status < 200 || env.status >= 300) {
        throw new DOMException("Failed to execute 'importScripts' on " +
                               "'WorkerGlobalScope': The script at '" + url +
                               "' failed to load.", 'NetworkError');
      }
      text = nat.utf8Decode(new Uint8Array(env.body || new ArrayBuffer(0)),
                            false);
      inlined['@' + url] = true;
      nat.evalScript(text, url);
    }
  }

  function structuredClone(v, opts) {
    try {
      return nat.clone(v);
    } catch (e) {
      throw new DOMException('The object could not be cloned: ' +
                             describe(e), 'DataCloneError');
    }
  }

  var performance = global.performance || {};

  /* Firefox's 1 ms resolution, as the page's performance.now() has
   * (polyfill.js shape step 7): Cloudflare's worker measures the
   * smallest step it can see and compares it with the claimed browser. */
  (function () {
    var raw = typeof performance.now === 'function' ?
      performance.now.bind(performance) :
      function () { return nat.now() - timeOrigin; };
    try { delete performance.now; } catch (e) { }
    var now = function now() { return Math.floor(raw()); };
    var target = Object.getPrototypeOf(performance);
    if (!target || target === Object.prototype) {
      target = performance;
    }
    try {
      Object.defineProperty(target, 'now', { value: now, writable: true,
        enumerable: true, configurable: true });
    } catch (e) {
      performance.now = now;
    }
  })();
  try { def(performance, 'timeOrigin', Date.now() - performance.now()); } catch (e) { }
  ['mark', 'measure', 'clearMarks', 'clearMeasures',
   'clearResourceTimings', 'setResourceTimingBufferSize'
  ].forEach(function (m) {
    if (typeof performance[m] !== 'function') {
      def(performance, m, function () { });
    }
  });
  ['getEntries', 'getEntriesByName', 'getEntriesByType'].forEach(function (m) {
    if (typeof performance[m] !== 'function') {
      def(performance, m, function () { return []; });
    }
  });
  if (typeof performance.toJSON !== 'function') {
    def(performance, 'toJSON', function () {
      return { timeOrigin: performance.timeOrigin };
    });
  }

  /* ---- Intl ------------------------------------------------------------ *
   * The page's Intl is polyfill.js; this runtime has none. The TypeScript
   * service (Monaco's tsWorker) builds an Intl.Collator at start-up and died
   * on "Intl is not defined". Locale-blind, English, just enough to run. */
  var Intl = global.Intl;
  if (typeof Intl !== 'object' || Intl === null) {
    var intlLocale = function (l) {
      if (Array.isArray(l)) {
        l = l[0];
      }
      return (typeof l === 'string' && l) ? l : 'en-US';
    };
    var intlSLO = function (l) {
      return l === undefined ? [] : typeof l === 'string' ? [l] :
               Array.prototype.slice.call(l).map(String);
    };
    var intlClass = function (init, methods) {
      function C(locales, options) {
        this._locale = intlLocale(locales);
        this._opts = options || {};
        if (init) {
          init.call(this);
        }
      }
      C.prototype.resolvedOptions = function () {
        var o = { locale: this._locale }, k;
        for (k in this._opts) {
          if (hasOwn.call(this._opts, k)) {
            o[k] = this._opts[k];
          }
        }
        return o;
      };
      for (var m in methods) {
        if (hasOwn.call(methods, m)) {
          C.prototype[m] = methods[m];
        }
      }
      C.supportedLocalesOf = intlSLO;
      return C;
    };
    var numCmp = function (a, b) {
      var re = /(\d+)|(\D+)/g, x = a.match(re) || [], y = b.match(re) || [];
      var i, n = Math.min(x.length, y.length), d;
      for (i = 0; i < n; i++) {
        if (/^\d/.test(x[i]) && /^\d/.test(y[i])) {
          d = Number(x[i]) - Number(y[i]);
        } else {
          d = x[i].localeCompare(y[i]);
        }
        if (d) {
          return d < 0 ? -1 : 1;
        }
      }
      return x.length - y.length;
    };
    var Collator = intlClass(function () {
      var o = this._opts, fold = o.sensitivity === 'base' ||
                                 o.sensitivity === 'accent';
      this.compare = function (a, b) {
        a = String(a);
        b = String(b);
        if (fold) {
          a = a.toLowerCase();
          b = b.toLowerCase();
        }
        var r = o.numeric ? numCmp(a, b) : a.localeCompare(b);
        return r < 0 ? -1 : r > 0 ? 1 : 0;
      };
    }, {});
    var Segmenter = intlClass(null, {
      segment: function (input) {
        var s = String(input), out = [], g = this._opts.granularity, m, i = 0;
        if (g === 'word') {
          var re = /[A-Za-z0-9_]+|[^A-Za-z0-9_]/g;
          while ((m = re.exec(s)) !== null) {
            out.push({ segment: m[0], index: m.index, input: s,
                       isWordLike: /\w/.test(m[0]) });
          }
        } else {
          Array.from(s).forEach(function (c) {
            out.push({ segment: c, index: i, input: s });
            i += c.length;
          });
        }
        out.containing = function (at) {
          for (var j = 0; j < out.length; j++) {
            if (at >= out[j].index && at < out[j].index + out[j].segment.length) {
              return out[j];
            }
          }
          return undefined;
        };
        return out;
      }
    });
    Intl = {
      Collator: Collator,
      Segmenter: Segmenter,
      NumberFormat: intlClass(null, {
        format: function (n) { return String(n); }
      }),
      DateTimeFormat: intlClass(null, {
        format: function (d) {
          return new Date(d === undefined ? Date.now() : d).toISOString();
        }
      }),
      PluralRules: intlClass(null, {
        select: function (n) { return n === 1 ? 'one' : 'other'; }
      }),
      RelativeTimeFormat: intlClass(null, {
        format: function (v, u) { return v + ' ' + u; }
      }),
      ListFormat: intlClass(null, {
        format: function (l) { return Array.from(l).join(', '); }
      }),
      DisplayNames: intlClass(null, {
        of: function (c) { return String(c); }
      }),
      Locale: function (tag) {
        this.baseName = String(tag);
        this.language = this.baseName.split('-')[0];
        this.toString = function () { return this.baseName; };
      },
      getCanonicalLocales: intlSLO
    };
  }

  var globals = {
    self: global,
    EventTarget: EventTarget, Event: Event, MessageEvent: MessageEvent,
    ErrorEvent: ErrorEvent, CustomEvent: CustomEvent,
    PromiseRejectionEvent: PromiseRejectionEvent,
    MessagePort: MessagePort, MessageChannel: MessageChannel,
    WorkerGlobalScope: WorkerGlobalScope,
    DedicatedWorkerGlobalScope: DedicatedWorkerGlobalScope,
    WorkerLocation: WorkerLocation, WorkerNavigator: WorkerNavigator,
    location: location, navigator: navigator,
    postMessage: postMessage, close: close, importScripts: importScripts,
    setTimeout: setTimeout, setInterval: setInterval,
    clearTimeout: clearTimeout, clearInterval: clearInterval,
    structuredClone: structuredClone, reportError: reportError,
    fetch: fetch, Headers: Headers, Request: Request, Response: Response,
    AbortController: AbortController, AbortSignal: AbortSignal,
    XMLHttpRequest: XMLHttpRequest,
    URL: URL, URLSearchParams: URLSearchParams,
    TextEncoder: TextEncoder, TextDecoder: TextDecoder,
    crypto: crypto, console: console, performance: performance,
    Intl: Intl,
    name: '', origin: '', isSecureContext: true,
    onmessage: null, onmessageerror: null, onerror: null,
    onunhandledrejection: null, onrejectionhandled: null,
    onlanguagechange: null, onoffline: null, ononline: null
  };

  var k;

  for (k in globals) {
    if (hasOwn.call(globals, k)) {
      /* Writable and configurable, as a real global's are: scripts do
       * assign `onmessage = ...` and even `self.fetch = wrapped`. */
      Object.defineProperty(global, k, {
        value: globals[k], writable: true, configurable: true,
        enumerable: /^on/.test(k)
      });
    }
  }

  try {
    Object.setPrototypeOf(global, DedicatedWorkerGlobalScope.prototype);
  } catch (e) { }

  /* Trusted Types, as on the page (polyfill.js has the reasoning): Firefox
   * has self.trustedTypes in a worker too, and Cloudflare's challenge worker
   * opens with trustedTypes.createPolicy(). eval() of the TrustedScript a
   * policy makes runs its text (quickjs.c, NSK_ttScript). */
  try {
  (function () {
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
  }());
  } catch (e) { }

  /* ---- the api nsk_worker.c drives -------------------------------------- */

  function init(rec) {
    var nav = (rec && rec.nav) || {};
    var n;

    selfUrl = String((rec && rec.url) || '');
    try {
      var u = new URL(selfUrl);

      locationRec = {};
      ['href', 'origin', 'protocol', 'host', 'hostname', 'port', 'pathname',
       'search', 'hash'].forEach(function (key) { locationRec[key] = u[key]; });
    } catch (e) {
      locationRec = { href: selfUrl, origin: 'null', protocol: '', host: '',
                      hostname: '', port: '', pathname: '', search: '',
                      hash: '' };
    }
    global.name = String((rec && rec.name) || '');
    global.origin = String((rec && rec.origin) || locationRec.origin);
    global.isSecureContext = rec && rec.secure !== undefined ?
      !!rec.secure : true;

    for (n in nav) {
      if (hasOwn.call(nav, n)) {
        Object.defineProperty(WorkerNavigator.prototype, n, {
          configurable: true, enumerable: true,
          get: (function (v) {
            return function () { return v; };
          })(nav[n])
        });
      }
    }
    if (!hasOwn.call(nav, 'onLine')) {
      Object.defineProperty(WorkerNavigator.prototype, 'onLine', {
        configurable: true, enumerable: true, get: function () { return true; }
      });
    }

    if (rec && rec.inlined && typeof rec.inlined.length === 'number') {
      for (n = 0; n < rec.inlined.length; n++) {
        inlined['@' + rec.inlined[n]] = true;
      }
    }
  }

  function run(src) {
    var t0 = nat.now();

    try {
      nat.evalScript(src, selfUrl || 'worker');
    } catch (e) {
      reportError(e);
    }
    log('script evaluated in ' + Math.round(nat.now() - t0) + ' ms');
  }

  function dispatch(env) {
    var ev, p;

    if (!env || typeof env !== 'object') {
      return;
    }
    switch (env.t) {
    case 'msg':
      ev = new MessageEvent('message', {
        data: env.data, ports: landPorts(env.ports)
      });
      fire(global, ev);
      break;
    case 'port':
      p = portFor(String(env.k));
      if (p) {
        p._deliver(env.data, landPorts(env.ports));
      }
      break;
    case 'pclose':
      closeKey(String(env.k));
      break;
    case 'fetchres':
      fetchAnswered(env);
      break;
    case 'msgerr':
      fire(global, new MessageEvent('messageerror', { data: null }));
      break;
    }
  }

  return { init: init, run: run, dispatch: dispatch, tick: tick };
})
