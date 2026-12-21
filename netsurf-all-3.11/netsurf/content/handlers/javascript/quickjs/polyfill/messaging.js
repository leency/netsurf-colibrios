/* ---- MessageChannel ---------------------------------------------- *
 * Same-thread ports.  Worth having beyond postMessage itself: every
 * core-js bundle probes `new MessageChannel()` to build its task queue,
 * and the stub constructor threw, taking the whole bundle down with it
 * (imgur's main.js died exactly here). */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, nsSetTimeout = nsk.nsSetTimeout,
      reportError = nsk.reportError, warn = nsk.warn;

  function MessagePortImpl() {
    this._peer = null;
    this._queue = [];
    this._started = false;
    this._listeners = [];
    this._onmessage = null;
  }

  MessagePortImpl.prototype._deliver = function (data, ports) {
    /* A MessageEvent with isTrusted true, as every browser delivers:
     * a bare object failed `e instanceof MessageEvent` and read
     * isTrusted as undefined -- both are bot-check staples. */
    var event = Object.create(global.MessageEvent ?
                              global.MessageEvent.prototype : Object.prototype);
    var props = { type: 'message', data: data, target: this,
                  currentTarget: this, srcElement: this, origin: '',
                  lastEventId: '', source: null, ports: ports || [],
                  isTrusted: true, bubbles: false, cancelable: false,
                  defaultPrevented: false, eventPhase: 2,
                  timeStamp: global.performance ? global.performance.now() : 0 };
    for (var pk in props) {
      try {
        Object.defineProperty(event, pk, { value: props[pk],
          enumerable: true, configurable: true, writable: pk !== 'isTrusted' });
      } catch (e) { }
    }

    if (!this._started) {
      this._queue.push(event);
      return;
    }
    /* Report rather than drop: core-js runs every setImmediate task
     * through this port, so a throw here is a whole library's worth of
     * work vanishing with nothing in the log to say so. */
    if (this._onmessage) {
      try {
        this._onmessage.call(this, event);
      } catch (e) { reportError(e); }
    }
    for (var i = 0; i < this._listeners.length; i++) {
      try {
        this._listeners[i].call(this, event);
      } catch (e) { reportError(e); }
    }
  };

  /* The transfer list matters here for exactly one reason: a MessagePort
   * sent through a port has to arrive as `event.ports[0]`, because that is
   * the only way the far side can ever reach it. Nothing is copied and
   * nothing is neutered -- both ends are this realm -- but dropping the
   * list entirely left the receiver reading `e.ports[0]` and finding
   * undefined.
   *
   * Telegram Web K wires its worker pool that way: the worker answers a
   * `port` event by handing the page one end of a fresh MessageChannel,
   * and every request after that goes through it. With no ports on the
   * event the client simply stopped -- idle, no error, waiting on a
   * handshake that could not complete. */
  MessagePortImpl.prototype.postMessage = function (data, transfer) {
    var peer = this._peer;
    var ports = workerPorts(transfer);

    /* A port whose far end is in a worker THREAD goes to it as an envelope
     * -- see "Workers on a thread of their own" below. Checked first: such
     * a port is `_shipped` too, and the document bridge would otherwise
     * take it for one of its own. */
    if (this._wproxy) {
      workerPortSend(this._wk, data, ports);
      return;
    }
    if (!this._shipped && peer && peer._shipped && peer._wk) {
      workerPortSend(peer._wk, data, ports);
      return;
    }

    /* A port whose far end is in another document goes through the router
     * in C instead of straight to a peer object -- see the port bridge
     * below. Which side we are decides the direction. */
    if (this._proxy) {
      portBridgeSend(this._link, true, data, ports);
      return;
    }
    if (this._shipped) {
      /* Transferring a port neuters it here: it belongs to the other
       * document now. Silently dropping is what the spec asks for, and it
       * is what keeps a page from talking to itself through a port it
       * believes it gave away. */
      return;
    }
    if (peer && peer._shipped) {
      portBridgeSend(peer._link, false, data, ports);
      return;
    }

    if (!peer) {
      return;
    }
    /* Delivery is always asynchronous, and a task rather than a microtask
     * -- schedulers built on this rely on yielding to the event loop. */
    nsSetTimeout(function () { peer._deliver(data, ports); }, 0);
  };

  MessagePortImpl.prototype.start = function () {
    if (this._started) {
      return;
    }
    this._started = true;

    /* When a bridged end is started matters: everything that arrived
     * before it sat in the queue, and a page that never starts its end is
     * indistinguishable in the C trace from one that answers. */
    if (this._link) {
      portTrace('start link=' + this._link +
                (this._proxy ? ' (proxy)' : ' (shipped)') +
                ' replaying=' + this._queue.length);
    }

    var queued = this._queue;
    this._queue = [];
    for (var i = 0; i < queued.length; i++) {
      this._deliver(queued[i].data, queued[i].ports);
    }
  };

  MessagePortImpl.prototype.close = function () {
    /* An end that crossed a document boundary has to say so, or the router
     * keeps the link -- and a page that opens a channel per request keeps
     * every one of them until it navigates. Closing the half the page KEPT
     * counts too: the link is recorded against the half that was shipped,
     * but disentangling either end ends the channel. */
    var link = this._link ||
               (this._peer !== null ? this._peer._link : 0);
    var wk = null;

    /* The same for a channel into a worker thread. */
    if (this._wproxy) {
      wk = this._wk;
      this._wproxy = false;
      this._wk = null;
    } else if (this._peer !== null && this._peer._wk) {
      wk = this._peer._wk;
      this._peer._wk = null;
    }
    if (wk !== null) {
      workerPortForget(wk.w, wk.key);
      if (wk.w._tid) {
        try {
          workerThreadPost(wk.w, { t: 'pclose', k: wk.key }, 0);
        } catch (e) { }
      }
    }

    this._peer = null;
    this._queue = [];

    if (link) {
      if (typeof global.__nsPortClose === 'function') {
        try { global.__nsPortClose(link); } catch (e) { }
      }
      delete shippedPorts[link];
      delete proxyPorts[link];
      this._link = 0;
    }
  };

  MessagePortImpl.prototype.addEventListener = function (type, fn) {
    if (type === 'message' && typeof fn === 'function') {
      this._listeners.push(fn);
      this.start();
    }
  };

  MessagePortImpl.prototype.removeEventListener = function (type, fn) {
    if (type !== 'message') {
      return;
    }
    for (var i = 0; i < this._listeners.length; i++) {
      if (this._listeners[i] === fn) {
        this._listeners.splice(i, 1);
        return;
      }
    }
  };

  MessagePortImpl.prototype.dispatchEvent = function (event) {
    this._deliver(event && event.data);
    return true;
  };

  /* Assigning onmessage implicitly starts the port. */
  Object.defineProperty(MessagePortImpl.prototype, 'onmessage', {
    configurable: true,
    enumerable: true,
    get: function () { return this._onmessage; },
    set: function (fn) {
      this._onmessage = typeof fn === 'function' ? fn : null;
      if (this._onmessage) {
        this.start();
      }
    }
  });

  function MessageChannelImpl() {
    this.port1 = new MessagePortImpl();
    this.port2 = new MessagePortImpl();
    this.port1._peer = this.port2;
    this.port2._peer = this.port1;
  }

  def('MessagePort', MessagePortImpl);
  def('MessageChannel', MessageChannelImpl);

  /* ---- MessagePorts across a document boundary ---------------------- *
   *
   * `postMessage(msg, targetOrigin, [port])` is how one document hands
   * another the far end of a MessageChannel, and a great deal of frame RPC
   * is built on nothing else: the opening message carries a port and every
   * request after it goes through the port, never through the window
   * again. Google's reCAPTCHA is one of those. The parent opens a channel,
   * posts `[port2]` into the anchor iframe, and waits on port1; the anchor
   * answers on the port it was given. With the transfer list dropped the
   * anchor received `event.ports == []`, could not answer, and the widget
   * turned into "Timed out." twenty seconds later -- with the checkbox
   * drawn, the click landing, and not one request going out. The window
   * trace showed exactly one message crossing in each direction and then
   * nothing, which is the signature of this and not of a network fault.
   *
   * A port cannot cross a heap any more than a message value can, so what
   * crosses is a LINK id (minted in desktop/post_message.c). The port that
   * was shipped stays right here, entangled with the peer its page kept;
   * the receiving document gets a stand-in carrying the same id. A post on
   * either end goes out through __nsPortSend and arrives at the other
   * through __nsPortDeliver, taking the same JSON serialisation -- and the
   * same limits -- as a window message.
   *
   * What that does not do: a stand-in cannot be shipped onward to a THIRD
   * document (it has no local peer to leave behind, so the chain would
   * have nowhere to route back through). Shipping one is refused rather
   * than half-done, and it keeps working where it is.
   */
  var shippedPorts = {};	/* link id -> the port that left */
  var proxyPorts = {};		/* link id -> the stand-in that arrived */

  /* The half of the port trail C cannot see: whether a message that was
   * delivered to this document found a port at all, and whether anything
   * was listening on it. A bridge that routes perfectly into a port nobody
   * started looks, from the C trace alone, exactly like one that works --
   * and both ends then sit waiting. Budgeted, like the PMSG trail. */
  var portTraceBudget = 60;

  function portTrace(msg) {
    if (portTraceBudget <= 0) {
      return;
    }
    portTraceBudget--;
    warn('PORT ' + msg);
  }

  function portState(port) {
    if (!port) {
      return 'none';
    }
    return (port._started ? 'started' : 'unstarted') +
           ' listeners=' + (port._listeners.length +
                            (port._onmessage ? 1 : 0)) +
           ' queued=' + port._queue.length;
  }

  function portBridgeSend(link, toHome, data, transfer) {
    if (!link || typeof global.__nsPortSend !== 'function') {
      return;
    }
    try {
      global.__nsPortSend(link, toHome, data, transfer || []);
    } catch (e) {
      /* A message that will not serialise is the page's problem, but not
       * one worth throwing back into a postMessage that has no way to
       * report it. Say it once, where the log will show it. */
      warn('port ' + link + ': message could not be sent (' +
           describe(e) + ')');
    }
  }

  /* C calls this for each entry of a transfer list. Answers whether the
   * entry really was a port of ours that had not already been shipped. */
  function nsPortShip(port, link) {
    if (!(port instanceof MessagePortImpl) || port._shipped ||
        port._proxy || port._wproxy || !link) {
      return false;
    }
    port._shipped = true;
    port._link = link;
    shippedPorts[link] = port;
    portTrace('ship link=' + link + ' peer=' + portState(port._peer));
    return true;
  }

  /* C calls this once per port id on an arriving message. */
  function nsPortMakeProxy(link) {
    var port = proxyPorts[link];

    if (port === undefined) {
      port = new MessagePortImpl();
      port._proxy = true;
      port._link = link;
      proxyPorts[link] = port;
      portTrace('proxy link=' + link + ' created');
    }
    return port;
  }

  /* C calls this with a message for this document's end of a link. */
  function nsPortDeliver(link, toHome, data, ports) {
    var port;

    if (toHome) {
      /* The shipped half belongs to the other document now, so what
       * arrives for it belongs to the half this page kept. */
      port = shippedPorts[link];
      port = port ? port._peer : null;
    } else {
      port = proxyPorts[link];
    }

    portTrace('deliver link=' + link + (toHome ? ' ->home ' : ' ->away ') +
              portState(port) +
              ' with=' + ((ports && ports.length) || 0));

    if (port) {
      port._deliver(data, ports || []);
    }
  }

  /* Reachable by name from C (JS_GetPropertyStr on the global, see
   * qjs_window.c), invisible to a page
   * enumerating its own window -- these are plumbing, not API. */
  function portBridgeExpose(name, fn) {
    try {
      Object.defineProperty(global, name, {
        value: fn, writable: true, configurable: true, enumerable: false
      });
    } catch (e) {
      global[name] = fn;
    }
  }

  portBridgeExpose('__nsPortShip', nsPortShip);
  portBridgeExpose('__nsPortMakeProxy', nsPortMakeProxy);
  portBridgeExpose('__nsPortDeliver', nsPortDeliver);

  /* ---- BroadcastChannel --------------------------------------------- *
   *
   * Channels opened under the same name in this document talk to each
   * other. The C side keeps the generated stub off the global on purpose
   * (nsq_unimplemented[], qjs_core.c), so without this the name is simply
   * absent -- and chatgpt.com's shell bundle constructs one at module
   * scope, where the ReferenceError took the whole module down.
   *
   * The scope is this browsing context. A channel does not reach another
   * tab (there is no broker to reach it through) nor a same-origin iframe
   * (that would have to ride the cross-document postMessage path in C, and
   * the sender's realm is not the receiver's). What it does honour is the
   * contract a page depends on *within* one document: a sender never hears
   * its own message, delivery is a task rather than a microtask, and
   * close() detaches. Code that elects a leader or nudges a sibling
   * component then behaves as written, instead of dying at construction.
   */
  var bcRegistry = {};

  function bcOrigin() {
    try {
      var loc = global.location;

      if (loc && loc.origin) {
        return loc.origin;
      }
      if (loc && loc.protocol && loc.host) {
        return loc.protocol + '//' + loc.host;
      }
    } catch (e) { }
    return '';
  }

  function BroadcastChannelImpl(name) {
    if (name === undefined) {
      throw new TypeError("Failed to construct 'BroadcastChannel': " +
                          '1 argument required, but only 0 present.');
    }

    /* The key is prefixed so a channel named "toString" or "__proto__"
     * cannot collide with something on Object.prototype. */
    var key = 'bc:' + String(name);
    var peers = bcRegistry[key];

    if (!peers) {
      peers = bcRegistry[key] = [];
    }
    peers.push(this);

    this._name = String(name);
    this._peers = peers;
    this._closed = false;
    this._listeners = [];
    this._onmessage = null;
    this._onmessageerror = null;
  }

  Object.defineProperty(BroadcastChannelImpl.prototype, 'name', {
    configurable: true, enumerable: true,
    get: function () { return this._name; }
  });

  BroadcastChannelImpl.prototype._deliver = function (data) {
    var event = { type: 'message', data: data, target: this,
                  currentTarget: this, origin: bcOrigin(), source: null,
                  lastEventId: '', ports: [] };
    var i;

    if (this._closed) {
      return;
    }
    if (this._onmessage) {
      try {
        this._onmessage.call(this, event);
      } catch (e) { reportError(e); }
    }
    for (i = 0; i < this._listeners.length; i++) {
      try {
        this._listeners[i].call(this, event);
      } catch (e) { reportError(e); }
    }
  };

  BroadcastChannelImpl.prototype.postMessage = function (data) {
    var self = this;
    var peers;

    if (this._closed) {
      throw new (global.DOMException || Error)(
        "Failed to execute 'postMessage' on 'BroadcastChannel': " +
        'Channel is closed', 'InvalidStateError');
    }

    /* The set of recipients is the one that existed when postMessage was
     * called: a channel opened by a handler running before delivery is not
     * one of them, and one closed in the meantime is skipped below. */
    peers = this._peers.slice();
    nsSetTimeout(function () {
      for (var i = 0; i < peers.length; i++) {
        if (peers[i] !== self && !peers[i]._closed) {
          peers[i]._deliver(data);
        }
      }
    }, 0);
  };

  BroadcastChannelImpl.prototype.close = function () {
    var peers = this._peers;
    var i;

    if (this._closed) {
      return;
    }
    this._closed = true;
    this._listeners = [];
    this._onmessage = null;

    for (i = 0; i < peers.length; i++) {
      if (peers[i] === this) {
        peers.splice(i, 1);
        break;
      }
    }
  };

  BroadcastChannelImpl.prototype.addEventListener = function (type, fn) {
    if (type === 'message' && typeof fn === 'function') {
      this._listeners.push(fn);
    }
  };

  BroadcastChannelImpl.prototype.removeEventListener = function (type, fn) {
    if (type !== 'message') {
      return;
    }
    for (var i = 0; i < this._listeners.length; i++) {
      if (this._listeners[i] === fn) {
        this._listeners.splice(i, 1);
        return;
      }
    }
  };

  BroadcastChannelImpl.prototype.dispatchEvent = function (event) {
    this._deliver(event && event.data);
    return true;
  };

  Object.defineProperty(BroadcastChannelImpl.prototype, 'onmessage', {
    configurable: true,
    enumerable: true,
    get: function () { return this._onmessage; },
    set: function (fn) {
      this._onmessage = typeof fn === 'function' ? fn : null;
    }
  });

  Object.defineProperty(BroadcastChannelImpl.prototype, 'onmessageerror', {
    configurable: true,
    enumerable: true,
    get: function () { return this._onmessageerror; },
    set: function (fn) {
      this._onmessageerror = typeof fn === 'function' ? fn : null;
    }
  });

  def('BroadcastChannel', BroadcastChannelImpl);

  /* ---- Worker ------------------------------------------------------- *
   *
   * Since 2026-09-18 most workers run on a thread of their own -- see
   * "Workers on a thread of their own" further down. What follows is the
   * older same-thread path, still taken by a worker the thread cannot
   * host, and its history.
   *
   * There was no second JS thread here, so this could not run a worker
   * script. It exists because the NAME being absent is far more destructive than
   * the feature being useless: chatgpt.com's desktop shell evaluates
   *
   *     class extends Worker { ... }
   *
   * at module scope in its voice-mode chunk, and `extends` needs the
   * binding whether or not anything ever constructs one.  The
   * ReferenceError took down the whole root module, so React never
   * hydrated, the composer stayed the server-rendered fallback <textarea>
   * with no listeners on it, and every key -- Enter included -- did only
   * what the textarea itself does.
   *
   * It used to stop there: a constructed Worker fired `error` at once and
   * postMessage() dropped the message, on the argument that a page hanging
   * on a reply that never comes is worse than one told plainly that there
   * is no worker.  That is still the fallback, but it is now the SECOND
   * choice.
   *
   * techpowerup.com's bot wall is why.  It builds a worker out of a Blob,
   * and the script it runs there is not a computation at all -- it is a
   * capability probe: does `crypto.subtle.digest` exist in a worker, is
   * `self.chrome` there, echo the challenge back.  Our `error` made the
   * wall log `step: workercrypto` to its own /.firewall/log-error and then
   * POST /verify without a usable token, which came back
   * `400 Invalid token`.  Nothing about that probe needs a second thread.
   *
   * So: run the script HERE, on this thread, in a scope shaped like a
   * worker's.  `self`, `postMessage`, `addEventListener` and `close` come
   * from the wrapper; `document`, `window` and friends are shadowed to
   * undefined, so a script asking "am I in a worker" is told yes; messages
   * cross in both directions as tasks, which is what keeps the ordering a
   * caller expects (construct, THEN assign onmessage, THEN receive).
   *
   * What this is not: there is no parallelism, so a worker that spins is a
   * worker that freezes the browser, and one that never returns to the
   * event loop starves the page it came from.  Message data is passed by
   * reference rather than structured-cloned -- both ends are the same
   * realm here, and a clone would lose more than it protects.
   * importScripts() cannot fetch synchronously, so what it names is read
   * and inlined ahead of the body instead (see the note on it below).  A
   * script that cannot be read at all, or cannot be compiled, falls back
   * to the old behaviour: fire `error` and say which it was.
   *
   * Still true, and worth knowing before leaning on this: `'Worker' in
   * window` answers true, so a feature-detecting page takes its worker
   * path.
   */
  function WorkerImpl(url, options) {
    var self = this;
    if (url === undefined) {
      throw new TypeError("Failed to construct 'Worker': " +
                          '1 argument required, but only 0 present.');
    }

    /* WebIDL converts the options before the URL is looked at, so `type`
     * is read even for an address that fails: web.telegram.org/k tests for
     * module workers with a getter on it and 'http://[', and called this
     * browser unsupported. Module workers already run here (see
     * _fetchSource). */
    var wtype = (options && options.type !== undefined) ?
      String(options.type) : 'classic';
    if (wtype !== 'classic' && wtype !== 'module') {
      throw new TypeError("Failed to construct 'Worker': The provided " +
                          "value '" + wtype + "' is not a valid enum " +
                          'value of type WorkerType.');
    }
    this._type = wtype;

    /* An address that does not parse is a SyntaxError, not a fetch of
     * 'http://[/' that fails later. */
    if (!/^(?:data|blob):/i.test(String(url)) &&
        typeof global.URL === 'function') {
      try {
        new global.URL(String(url), String((global.location || {}).href));
      } catch (e) {
        throw new DOMException("Failed to construct 'Worker': The URL '" +
                               String(url) + "' is invalid.", 'SyntaxError');
      }
    }

    /* Absolute from here on: importScripts() and fetch() resolve against
     * it, and a relative one (t.me's '/js/tgsticker-worker.js') sent
     * 'rlottie-wasm.js' to the page's directory instead of the worker's. */
    this._url = /^(?:data|blob):/i.test(String(url)) ? String(url) :
      resolveWorkerUrl(url, (global.location || {}).href);
    this._name = options && options.name !== undefined ?
      String(options.name) : '';
    this._tid = 0;		/* non-zero: running on a thread of its own */
    this._wports = null;
    this._listeners = { message: [], error: [], messageerror: [] };
    this._onmessage = null;
    this._onerror = null;
    this._onmessageerror = null;
    this._dead = false;
    this._scope = null;
    this._queue = [];
    this._inlined = null;

    /* Booted as a task, not here: the caller assigns onmessage on the line
     * after `new Worker(...)`, and a script that posts immediately would
     * otherwise be talking to a Worker with nothing listening on it yet. */
    this._failing = nsSetTimeout(function () {
      self._failing = null;
      self._boot();
    }, 0);
  }

  /* A worker scope has an IDENTITY, and scripts test it.
   *
   *     typeof WorkerGlobalScope !== 'undefined' &&
   *     self instanceof WorkerGlobalScope
   *
   * is how a bundle that ships to both sides asks which side it is running
   * on. `typeof document === 'undefined'` is the older spelling and the one
   * this scope already answered; the instanceof form needs a constructor to
   * point at, and nsgenbind's stub for it is suppressed (see
   * nsq_unimplemented[], qjs_core.c), so the name was simply absent.
   *
   * Telegram Web K's message port registers `self` as the port it answers
   * on only when that test passes. With it failing, both of its workers
   * booted, took delivery of every request the page made -- and answered
   * none of them: no error, no traffic, a client idle for ever on a
   * handshake that could not complete.
   *
   * The prototypes stay EMPTY on purpose. The worker body runs inside
   * `with (self)`, so anything named on them would shadow an identifier of
   * the script's own.
   */
  function WorkerGlobalScopeImpl() {
    throw new TypeError('Illegal constructor');
  }

  function DedicatedWorkerGlobalScopeImpl() {
    throw new TypeError('Illegal constructor');
  }

  DedicatedWorkerGlobalScopeImpl.prototype =
    Object.create(WorkerGlobalScopeImpl.prototype);
  DedicatedWorkerGlobalScopeImpl.prototype.constructor =
    DedicatedWorkerGlobalScopeImpl;

  /* NOT on the page's global -- a real browser has neither name there, and
   * pages test for exactly that to decide which side they are running on.
   *
   * Facebook's bootloader is the case that made this expensive
   * (meta.com, 2026-09-09):
   *
   *     ExecutionEnvironment.isInWorker = typeof WorkerGlobalScope == "function"
   *     BootloaderDocumentInserter.batchDOMInsert = function (cb) {
   *       if (ExecutionEnvironment.isInWorker) { cb(null); return }
   *       var frag = document.createDocumentFragment();
   *       cb(frag); getDOMContainerNode().appendChild(frag);
   *     }
   *
   * With the name defined on the window, every page believed it was a
   * worker: batchDOMInsert handed the loader `null` instead of a document
   * fragment, `nullthrows()` threw inside Bootloader.loadResources(), and
   * NOTHING lazily loaded ever arrived -- three sections of meta.com's home
   * page sat on their spinners for ever, the site retried, and the retries
   * are what kept the document re-boxing (and the header flickering) until
   * the tab was closed. The only visible trace was one
   * "Unable to resolve resource ..." further down the log.
   *
   * The scope object gets them below instead, which is where the identity
   * test that motivated them (`self instanceof WorkerGlobalScope`, Telegram
   * Web K) actually reads them from. */
  var WORKER_SCOPE_CTORS = {
    WorkerGlobalScope: WorkerGlobalScopeImpl,
    DedicatedWorkerGlobalScope: DedicatedWorkerGlobalScopeImpl
  };

  /* What a DedicatedWorkerGlobalScope carries beyond the handful of members
   * the wrapper below builds by hand: the timers, the network and storage
   * entry points, and the constructors a worker is expected to have. Names
   * absent from the page global are skipped, so this stays honest about what
   * the port actually implements. */
  var WORKER_SCOPE_GLOBALS = [
    'setTimeout', 'clearTimeout', 'setInterval', 'clearInterval',
    'queueMicrotask', 'structuredClone', 'reportError',
    'atob', 'btoa', 'fetch', 'createImageBitmap',
    'crypto', 'indexedDB', 'caches', 'performance', 'navigator', 'console',
    'origin', 'isSecureContext',
    'XMLHttpRequest', 'WebSocket', 'EventSource', 'BroadcastChannel',
    'MessageChannel', 'MessagePort', 'Worker',
    'Blob', 'File', 'FileReader', 'FormData',
    'URL', 'URLSearchParams', 'TextEncoder', 'TextDecoder',
    'TextEncoderStream', 'TextDecoderStream',
    'CompressionStream', 'DecompressionStream',
    'ReadableStream', 'WritableStream', 'TransformStream',
    'Headers', 'Request', 'Response', 'AbortController', 'AbortSignal',
    'ImageData', 'OffscreenCanvas', 'OffscreenCanvasRenderingContext2D',
    'WebAssembly', 'Event', 'ErrorEvent',
    'MessageEvent', 'CustomEvent', 'ProgressEvent', 'DOMException',
    /* The scope's own interfaces are NOT here: they do not exist on the
     * page's global at all (see WORKER_SCOPE_CTORS), so there is nothing
     * for workerForward() to copy. They are put on the scope directly. */
    /* The ECMAScript builtins. A bare `Array` resolves out of the with
     * scope to the page's global and always worked, but `self.Array` and
     * `globalThis.Array` are property reads on the scope OBJECT and found
     * nothing there. Google Sheets' calcworker deserializes every message
     * through `new globalThis.Array(n)`, so the worker booted and then
     * died on the first real payload -- reported upstream only as
     * "Error creating CalcWorker", five refetch-recompile rounds of a
     * 3.7 MB script before the site reloaded the whole page. Same realm,
     * so copying the references is safe. */
    'Object', 'Function', 'Array', 'String', 'Number', 'Boolean',
    'Symbol', 'Date', 'Math', 'JSON', 'RegExp',
    'Error', 'EvalError', 'RangeError', 'ReferenceError', 'SyntaxError',
    'TypeError', 'URIError', 'AggregateError',
    'Promise', 'Map', 'Set', 'WeakMap', 'WeakSet',
    'WeakRef', 'FinalizationRegistry',
    'ArrayBuffer', 'SharedArrayBuffer', 'DataView',
    'Int8Array', 'Uint8Array', 'Uint8ClampedArray',
    'Int16Array', 'Uint16Array', 'Int32Array', 'Uint32Array',
    'Float16Array', 'Float32Array', 'Float64Array',
    'BigInt64Array', 'BigUint64Array', 'BigInt',
    'Proxy', 'Reflect', 'Intl', 'eval',
    'parseInt', 'parseFloat', 'isNaN', 'isFinite',
    'decodeURI', 'decodeURIComponent', 'encodeURI', 'encodeURIComponent',
    'escape', 'unescape', 'NaN', 'Infinity'
  ];

  function workerForward(scope, name) {
    var v, w;

    if (scope[name] !== undefined) {
      return;
    }
    try {
      v = global[name];
    } catch (e) {
      return;
    }
    if (v === undefined || v === null) {
      return;
    }
    if (typeof v === 'function' && !v.prototype) {
      /* A plain function (setTimeout and friends): several are bindings
       * that require the Window as their receiver, and `self.setTimeout()`
       * would call them on the scope object.
       *
       * "No .prototype" is not the same as "not a constructor", though:
       * `Proxy` is a constructor and has none, so it lands here too, and
       * `new Proxy(target, handler)` then ran the wrapper as a constructor
       * -- whose body called Proxy WITHOUT new. "TypeError: must be called
       * with new", thrown while the worker script was still evaluating, so
       * the scope was never published and every message the page posted
       * queued for a worker that would never read one.
       *
       * web.telegram.org/a is that worker: its local database wraps each
       * table in a Proxy at module scope, so the API worker died on load
       * and the client sat on its spinner with no connection and nothing
       * in the log. Construct when constructed, call when called. */
      w = function () {
        if (this instanceof w && typeof Reflect !== 'undefined' &&
		Reflect.construct) {
          return Reflect.construct(v, arguments, v);
        }
        return v.apply(global, arguments);
      };
      scope[name] = w;
      return;
    }
    scope[name] = v;
  }

  /* The source of a worker script, when it can be had without a fetch.
   *
   * URL.createObjectURL() in this port hands back a data: URL carrying the
   * blob's own bytes (see its own note), so the Blob-built workers that
   * fingerprinters and bundlers produce are readable in-process.  A
   * http(s) worker URL is not: that would need a synchronous fetch, and
   * the honest answer for one is the error event. */
  function workerSource(url) {
    var comma, head, body;

    if (url.slice(0, 5) !== 'data:') {
      return null;
    }

    comma = url.indexOf(',');
    if (comma < 0) {
      return null;
    }

    head = url.slice(5, comma);
    body = url.slice(comma + 1);

    if (head.slice(-7) === ';base64') {
      if (typeof atob !== 'function') {
        return null;
      }
      try { return atob(body); } catch (e) { return null; }
    }

    try { return decodeURIComponent(body); } catch (e) { return body; }
  }

  /* Fetch a worker script that is not carried in its own URL.
   *
   * The old answer for a http(s) worker URL was the error event, on the
   * grounds that reading it would need a SYNCHRONOUS fetch. It does not:
   * booting is already deferred to a task, and anything the page posts in
   * the meantime is queued -- so the boot can simply wait for an ordinary
   * async GET and pick up where it left off.
   *
   * That was the last thing between this port and Telegram Web K. Its
   * MTProto and crypto workers are served from https://web.telegram.org/k/,
   * and both are self-contained classic bundles (no import/export, despite
   * being constructed with {type:'module'}), so evaluating one here is the
   * same job the Blob-built workers already get. Without them the client
   * loaded, ran, and then reported `worker error` for every request it
   * would have made.
   *
   * Same-origin only, which is what the spec allows a worker URL to be
   * anyway; a cross-origin one fails the fetch and lands on the same error
   * event as before.
   */
  WorkerImpl.prototype._fetchSource = function (done) {
    fetchWorkerText(this._url, done);
  };

  function fetchWorkerText(url, done) {
    var xhr;

    if (typeof global.XMLHttpRequest !== 'function') {
      done(null);
      return;
    }

    try {
      xhr = new global.XMLHttpRequest();
      xhr.open('GET', url, true);
    } catch (e) {
      done(null);
      return;
    }

    xhr.onreadystatechange = function () {
      var text;

      if (xhr.readyState !== 4) {
        return;
      }
      try {
        text = xhr.responseText;
      } catch (e) {
        text = null;
      }
      /* status 0 with a body is a file: URL, which reports no status. */
      if (text && ((xhr.status >= 200 && xhr.status < 300) ||
                   xhr.status === 0)) {
        done(String(text));
      } else {
        done(null);
      }
    };

    try {
      xhr.send(null);
    } catch (e) {
      done(null);
    }
  }

  /* importScripts(), by inlining what it names before the body runs.
   *
   * The call is synchronous by spec and there is no synchronous fetch on
   * this thread, so the old answer was to throw -- and that is exactly
   * where Google's reCAPTCHA stopped. Its worker is a single line,
   * `importScripts('.../recaptcha__en.js')`: the throw killed the worker
   * during evaluation, the anchor iframe went on waiting for a reply that
   * could never come, and twenty seconds later the checkbox became "Timed
   * out." without one request to /reload ever leaving the machine. There
   * is no fallback path to take instead -- `'Worker' in window` answers
   * true here, so the widget commits to the worker.
   *
   * So read the body first: find the importScripts() calls whose arguments
   * are plain string literals, fetch those (ordinary GETs -- a worker
   * import is allowed to be cross-origin, and this one is: google.com's
   * worker imports gstatic.com), and prepend them to the body in source
   * order, transitively. The call that named them is then a no-op, because
   * the scope already holds what it asked for; a call naming anything else
   * still throws, now with the URL in the message.
   *
   * The limits are a static scan's: a URL built at runtime is invisible,
   * and an import inside a branch is hoisted to the top instead of running
   * when the branch is taken. Bundles that use importScripts at all open
   * with it, so neither has bitten yet.
   */
  function importScriptUrls(src) {
    var re = /importScripts\s*\(([^)]*)\)/g;
    var lits = /'[^']*'|"[^"]*"/g;
    var urls = [];
    var m, args, lit, i;

    while ((m = re.exec(String(src))) !== null) {
      args = m[1];
      lit = args.match(lits);
      if (lit === null) {
        continue;
      }
      /* Anything besides a bare list of literals -- a variable, a
       * concatenation -- is left for the runtime call to complain about. */
      if (args.replace(lits, '').replace(/[\s,]/g, '') !== '') {
        continue;
      }
      for (i = 0; i < lit.length; i++) {
        urls.push(lit[i].slice(1, -1));
      }
    }
    return urls;
  }

  function resolveWorkerUrl(url, base) {
    try {
      return new global.URL(String(url), String(base)).href;
    } catch (e) {
      return String(url);
    }
  }

  /* Fetch the transitive importScripts() closure of `src` into `out`, with
   * each imported script placed ahead of the one that imported it. */
  function collectImports(src, base, depth, seen, out, done) {
    var urls = importScriptUrls(src);
    var i = 0;

    function step() {
      var url;

      if (i >= urls.length) {
        done(true, null);
        return;
      }
      url = resolveWorkerUrl(urls[i++], base);
      if (seen['@' + url]) {
        step();
        return;
      }
      seen['@' + url] = true;
      fetchWorkerText(url, function (text) {
        if (text === null) {
          done(false, url);
          return;
        }
        if (depth > 0) {
          collectImports(text, url, depth - 1, seen, out,
                         function (ok, bad) {
            if (!ok) {
              done(false, bad);
              return;
            }
            out.push(text);
            step();
          });
          return;
        }
        out.push(text);
        step();
      });
    }

    step();
  }

  WorkerImpl.prototype._boot = function () {
    var worker = this;
    var src = workerSource(this._url);

    if (this._dead) {
      return;
    }
    if (src !== null) {
      this._bootWith(src);
      return;
    }

    this._fetchSource(function (text) {
      if (worker._dead) {
        return;
      }
      if (text === null) {
        worker._fire('error', {
          message: 'Worker script could not be read on this thread',
          filename: worker._url, lineno: 0, colno: 0, error: null
        });
        return;
      }
      worker._bootWith(text);
    });
  };

  WorkerImpl.prototype._bootWith = function (src) {
    var worker = this;
    var seen = {};
    var out = [];

    if (importScriptUrls(src).length === 0) {
      this._inlined = seen;
      this._start(src);
      return;
    }

    collectImports(src, this._url, 3, seen, out, function (ok, bad) {
      if (worker._dead) {
        return;
      }
      if (!ok) {
        worker._fire('error', {
          message: 'importScripts: could not read ' + bad,
          filename: worker._url, lineno: 0, colno: 0, error: null
        });
        return;
      }
      worker._inlined = seen;
      worker._start(out.join('\n;\n') + '\n;\n' + src);
    });
  };

  /* On a thread of its own when it can be (see below), here when not. */
  WorkerImpl.prototype._start = function (src) {
    if (this._spawnThread(src)) {
      return;
    }
    this._run(src);
  };

  /* WorkerLocation: the whole URL, not just its href.
   *
   * `{href: url}` was enough while every worker came from a Blob, whose URL
   * has no interesting parts. A http(s) one does, and a worker reads them:
   * Telegram Web K passes its protocol version in the query
   * (`index.worker.js?__tweb_threaded_worker_protocol=4`) and the bundle
   * greets itself with `location.search.indexOf(...)` -- against an absent
   * `search` that is "cannot read property 'indexOf' of undefined", thrown
   * before the worker installs its message handler, so the client saw a
   * dead worker with no explanation.
   */
  function workerLocation(url) {
    var loc = { href: String(url), protocol: '', host: '', hostname: '',
                port: '', pathname: '', search: '', hash: '', origin: '' };
    var u = null;
    var k;

    try {
      u = new global.URL(String(url), (global.location || {}).href);
    } catch (e) {
      u = null;
    }

    if (u !== null) {
      for (k in loc) {
        if (Object.prototype.hasOwnProperty.call(loc, k) &&
            typeof u[k] === 'string') {
          loc[k] = u[k];
        }
      }
    } else {
      /* A URL this port cannot parse (a data: worker, most likely). Keep
       * href, and leave the parts as the empty strings a script can still
       * call indexOf on. */
      loc.href = String(url);
    }

    loc.toString = function () { return this.href; };
    return loc;
  }

  WorkerImpl.prototype._run = function (src) {
    var worker = this;
    var scope, factory, i;


    scope = {
      name: '',
      location: workerLocation(this._url),
      onmessage: null,
      onmessageerror: null,
      onerror: null,
      _listeners: { message: [], error: [], messageerror: [] },
      postMessage: function (data, transfer) {
        worker._fromWorker(data, transfer);
      },
      addEventListener: function (type, fn) {
        if (typeof fn === 'function' && this._listeners[type]) {
          this._listeners[type].push(fn);
        }
      },
      removeEventListener: function (type, fn) {
        var list = this._listeners[type], k;

        if (!list) { return; }
        for (k = 0; k < list.length; k++) {
          if (list[k] === fn) { list.splice(k, 1); return; }
        }
      },
      dispatchEvent: function () { return true; },
      close: function () { worker._dead = true; }
    };
    scope.self = scope;
    scope.globalThis = scope;

    /* ...and it IS a DedicatedWorkerGlobalScope, so `self instanceof
     * WorkerGlobalScope` answers the way a worker script expects. Object
     * .prototype stays in the chain behind those two empty prototypes, as
     * a real worker global has it too. */
    try {
      Object.setPrototypeOf(scope, DedicatedWorkerGlobalScopeImpl.prototype);
    } catch (e) { }

    /* The rest of WorkerGlobalScope, forwarded from the page.
     *
     * A bare `setTimeout(...)` inside the worker body resolves outward to the
     * page's copy, so the gap was invisible -- until a bundle reached for
     * `self.setInterval(...)` instead and got "undefined is not a function",
     * thrown inside the worker where nothing was listening. Telegram Web A's
     * API worker throttles with exactly that, and retried the failed init in
     * a loop for as long as the page was open.
     *
     * The list is the surface a real DedicatedWorkerGlobalScope has, and no
     * more: `document`, `window` and friends stay shadowed to undefined,
     * which is how a script asks whether it is in a worker. Functions are
     * wrapped rather than copied because several of these are bindings that
     * insist on the Window as their receiver.
     */
    for (i = 0; i < WORKER_SCOPE_GLOBALS.length; i++) {
      workerForward(scope, WORKER_SCOPE_GLOBALS[i]);
    }

    /* The scope's own interfaces. A real worker global carries these and a
     * script reaches for them by bare name inside `with (self)`; they live
     * only here, never on the page's global, because their presence there
     * is how a page decides it is running in a worker. */
    for (var wk in WORKER_SCOPE_CTORS) {
      if (Object.prototype.hasOwnProperty.call(WORKER_SCOPE_CTORS, wk) &&
          scope[wk] === undefined) {
        try {
          scope[wk] = WORKER_SCOPE_CTORS[wk];
        } catch (e) { }
      }
    }

    /* The wrapper declares the handler names, so the sloppy-mode
     * `onmessage = function ...` a worker script writes lands in this
     * scope rather than on the page's window; the accessor it returns is
     * how the delivery path reads that back afterwards.  The shadowed
     * arguments are what make `typeof document === "undefined"` -- the
     * usual "am I in a worker" test -- answer the way it should.
     *
     * The body runs inside `with (self)`, which is what makes the scope
     * object behave like a global OBJECT rather than merely look like one.
     * Every UMD bundle publishes itself with
     *
     *     (typeof globalThis !== 'undefined' ? globalThis : self).lottie = ...
     *
     * and then reads it back as a bare `lottie`.  With `self` only a
     * parameter, the assignment lands on a plain object and the bare read
     * walks straight past it to the page's scope: `ReferenceError: lottie is
     * not defined`, thrown inside the worker's own onmessage, where nobody is
     * listening.  airbnb's price-tag animation died exactly there -- the
     * player booted, the page posted `load`, and nothing ever came back.
     *
     * `with` costs: identifier lookup inside the whole body goes through the
     * scope object, so a worker's hot loop is slower than it could be.  That
     * is the right trade here -- the alternative is a worker realm of its
     * own, and until then the fast version of this simply does not run.
     * Keeping Object.prototype in the scope's chain is deliberate: a real
     * WorkerGlobalScope has it too, so a bare `toString` resolving to
     * Object.prototype.toString is what a worker actually sees.
     *
     * The `var onmessage` still comes first, so a script that declares its
     * own shadows the scope property and the _handler() accessor below
     * finds it; a script that just assigns now lands on scope.onmessage,
     * which _deliver() reads first.  Both paths were already there. */
    function workerFactory(body) {
      return Function(
        'self', 'globalThis', 'postMessage', 'addEventListener',
        'removeEventListener', 'close', 'location', 'importScripts',
        'window', 'document', 'parent', 'top', 'frames', 'localStorage',
        'var onmessage, onerror, onmessageerror;' + body +
        ';return function () { return onmessage; };');
    }
    /* The body goes inside an IIFE within the `with`, not bare in it.
     *
     * Bare, every top-level `function` declaration in the body is a
     * block-scoped var of the with block (annex B), and QuickJS resolves
     * every identifier in that block by walking the scope's var chain
     * linearly -- Google Sheets' 3.7 MB calcworker declares ~8000
     * functions there, and compiling it went quadratic: 60+ seconds on
     * the device, per attempt, five attempts before the site gave up
     * (docs.google.com took 400 s to settle). Inside the IIFE the same
     * declarations are plain function-scope vars, found through the
     * compiler's hash table: 9.0 s -> 0.3 s on the host for that body.
     *
     * The UMD idiom the `with` exists for still works -- a bare read
     * falls out of the IIFE scope into the with scope and lands on
     * whatever was published on self. `.call(self)` keeps the other
     * worker convention alive: a real worker's top-level `this` is the
     * global scope itself (Closure bundles open with `ma = this || self`),
     * where the factory's `this` is the page window.
     *
     * The tail inside the IIFE covers the one loss: a script that
     * declares `var onmessage = f` at its top level now declares an
     * IIFE-local the _handler() accessor can no longer see, so publish
     * it on self before the IIFE returns. */
    /* A worker body reaches the compiler through Function(), past the
     * seams (qjs_exec.c, qjs_modules.c) where page scripts get nsk_jsfix.c's
     * rewrites -- so ask for them here. Telegram Web A's MTProto worker
     * spent 45% of its samples in the pure-JS AES that the
     * cryptography-aes rewrite hands to C. */
    if (typeof global.__nsJsfix === 'function') {
      try {
        var fixedSrc = global.__nsJsfix(String(src), String(this._url));

        if (typeof fixedSrc === 'string') {
          src = fixedSrc;
        }
      } catch (e) { }
    }
    try {
      factory = workerFactory(
        'with (self) {(function () {' + String(src) +
        '\nif (typeof onmessage === "function" && self.onmessage == null)' +
        ' self.onmessage = onmessage;' +
        '}).call(self);}');
    } catch (e) {
      /* `with` is worth a second attempt without it.
       *
       * QuickJS mis-compiles some large bundles inside a `with` block --
       * "InternalError: inconsistent stack size", from the bytecode pass,
       * for a source that compiles cleanly on its own. Telegram Web A's
       * 762 KB worker is one, and the whole client stopped there: the
       * worker never evaluated, so MTProto never opened a socket and the
       * login QR span for ever.
       *
       * Without `with`, `self` is a parameter rather than a scope, so the
       * UMD idiom the with-block exists for (publish on globalThis, read
       * back bare) breaks -- but the far more common `onmessage = ...`
       * still lands on the factory's own `var onmessage`, which is exactly
       * what _handler() below was written to read. A worker that runs with
       * one idiom unsupported beats a worker that does not run.
       */
      try {
        factory = workerFactory(String(src));
        warn('worker: ' + this._url + ' would not compile inside with(self)' +
             ' (' + describe(e) + '); running without it');
      } catch (e2) {
        this._fire('error', {
          message: 'Worker script failed to compile: ' + e2,
          filename: this._url, lineno: 0, colno: 0, error: e2
        });
        return;
      }
    }
    try {
      scope._handler = factory(
        scope, scope, scope.postMessage,
        function (t, f) { scope.addEventListener(t, f); },
        function (t, f) { scope.removeEventListener(t, f); },
        scope.close, scope.location,
        /* Everything a static scan could see is already above this point,
         * in source order, so the call that named it has nothing left to
         * do. What it could not see still has no way to be fetched here. */
        function () {
          var inlined = worker._inlined || {};
          var i, url;

          for (i = 0; i < arguments.length; i++) {
            url = resolveWorkerUrl(arguments[i], worker._url);
            if (inlined['@' + url]) {
              continue;
            }
            throw new Error('importScripts: ' + url + ' was not inlined ' +
                            'before the worker ran, and there is no ' +
                            'synchronous fetch on this thread');
          }
        },
        undefined, undefined, undefined, undefined, undefined, undefined);
    } catch (e) {
      /* The script died while evaluating, so _scope is never set and
       * every postMessage from the page queues for a worker that will
       * never read it. A page whose protocol lives in a worker then
       * simply waits, with nothing anywhere to say why -- unless the
       * page installed an onerror handler, and the ones that matter
       * do not. Say it here. */
      warn('worker: ' + this._url + ' threw while evaluating: ' +
           describe(e));
      this._fire('error', {
        message: '' + (e && e.message ? e.message : e),
        filename: this._url, lineno: 0, colno: 0, error: e
      });
      return;
    }
    this._scope = scope;

    /* Anything the page posted while the script was still a pending task. */
    for (i = 0; i < this._queue.length; i++) {
      this._deliver(this._queue[i].data, this._queue[i].ports);
    }
    this._queue = [];
  };

  /* page -> worker */
  WorkerImpl.prototype._deliver = function (data, ports) {
    var scope = this._scope;
    var event, handler, list, i;

    if (this._dead || scope === null) {
      return;
    }
    event = { type: 'message', data: data, origin: '', lastEventId: '',
              source: null, ports: ports || [],
              target: scope, currentTarget: scope,
              preventDefault: function () { },
              stopPropagation: function () { },
              stopImmediatePropagation: function () { } };

    handler = scope.onmessage;
    if (typeof handler !== 'function' && typeof scope._handler === 'function') {
      handler = scope._handler();
    }
    if (typeof handler === 'function') {
      try { handler.call(scope, event); } catch (e) { reportError(e); }
    }

    list = scope._listeners.message;
    for (i = 0; i < list.length; i++) {
      try { list[i].call(scope, event); } catch (e) { reportError(e); }
    }
  };

  /* Which of a transfer list's entries are MessagePorts.
   *
   * The list itself is ignored -- both ends are the same realm here, so
   * nothing is copied and nothing needs detaching -- but a port has to
   * arrive as `event.ports[0]`, because that is the only way the receiving
   * side can ever reach it. Telegram Web K hands its worker one port per
   * client tab and then talks over nothing else; with an empty `ports` the
   * worker booted, read no port, and answered no request.
   */
  function workerPorts(transfer) {
    var list = transfer;
    var out = [];
    var i, v;

    if (list && !isArrayLike(list) && list.transfer) {
      list = list.transfer;		/* postMessage(data, {transfer}) */
    }
    if (!isArrayLike(list)) {
      return out;
    }
    for (i = 0; i < list.length; i++) {
      v = list[i];
      if (v && typeof v === 'object' &&
          typeof v.postMessage === 'function' &&
          typeof v.start === 'function') {
        out.push(v);
      }
    }
    return out;
  }

  function isArrayLike(v) {
    return !!v && typeof v === 'object' && typeof v.length === 'number';
  }

  /* worker -> page */
  WorkerImpl.prototype._fromWorker = function (data, transfer) {
    var worker = this;
    var ports = workerPorts(transfer);

    if (this._dead) {
      return;
    }

    nsSetTimeout(function () {
      worker._fire('message', { data: data, origin: '', lastEventId: '',
                                source: null, ports: ports });
    }, 0);
  };

  WorkerImpl.prototype._fire = function (type, props) {
    var event = { type: type, target: this, currentTarget: this,
                  bubbles: false, cancelable: true, defaultPrevented: false,
                  preventDefault: function () { }, stopPropagation: function () { },
                  stopImmediatePropagation: function () { } };
    var handler = this['_on' + type];
    var list = this._listeners[type] || [];
    var i;

    for (i in props) {
      if (Object.prototype.hasOwnProperty.call(props, i)) {
        event[i] = props[i];
      }
    }

    if (this._dead) {
      return;
    }
    if (handler) {
      try { handler.call(this, event); } catch (e) { reportError(e); }
    }
    for (i = 0; i < list.length; i++) {
      try { list[i].call(this, event); } catch (e) { reportError(e); }
    }
  };

  /* Queued until the script has been evaluated, then delivered as a task:
   * a worker never sees a message inside the caller's own stack. */
  WorkerImpl.prototype.postMessage = function (data, transfer) {
    var worker = this;
    var ports = workerPorts(transfer);

    if (this._dead) {
      return;
    }
    if (this._tid) {
      this._postThread(data, ports);
      return;
    }
    if (this._scope === null) {
      this._queue.push({ data: data, ports: ports });
      return;
    }
    nsSetTimeout(function () { worker._deliver(data, ports); }, 0);
  };

  WorkerImpl.prototype.terminate = function () {
    if (this._tid) {
      try { global.__nsWorkerTerminate(this._tid); } catch (e) { }
      workerThreadDrop(this);
    }
    this._dead = true;
    this._scope = null;
    this._queue = [];
    if (this._failing !== null && typeof clearTimeout === 'function') {
      clearTimeout(this._failing);
      this._failing = null;
    }
  };

  WorkerImpl.prototype.addEventListener = function (type, fn) {
    if (typeof fn === 'function' && this._listeners[type]) {
      this._listeners[type].push(fn);
    }
  };

  WorkerImpl.prototype.removeEventListener = function (type, fn) {
    var list = this._listeners[type];
    var i;

    if (!list) {
      return;
    }
    for (i = 0; i < list.length; i++) {
      if (list[i] === fn) {
        list.splice(i, 1);
        return;
      }
    }
  };

  WorkerImpl.prototype.dispatchEvent = function (event) {
    this._fire(event && event.type, event);
    return true;
  };

  (function () {
    var names = ['message', 'error', 'messageerror'];
    var i;

    for (i = 0; i < names.length; i++) {
      (function (name) {
        Object.defineProperty(WorkerImpl.prototype, 'on' + name, {
          configurable: true,
          enumerable: true,
          get: function () { return this['_on' + name]; },
          set: function (fn) {
            this['_on' + name] = typeof fn === 'function' ? fn : null;
          }
        });
      })(names[i]);
    }
  })();

  /* ---- Workers on a thread of their own ------------------------------ *
   *
   * Everything above runs a worker HERE, on the page's thread, and for a
   * worker that computes, that means the page stops while it does. Google's
   * reCAPTCHA is where that stopped being survivable: its worker evaluates
   * the whole 844 KB library on start-up -- 22 s on the device, in one task
   * -- while the anchor and challenge frames wait on each other over ports
   * with a 15 s deadline per request. Every message was sent; none was
   * delivered in time.
   *
   * So a worker now gets a QuickJS runtime of its own on a ColibriOS thread
   * (nsk_worker.c), with a global scope built for it (nsk_worker_boot.js).
   * The two sides share nothing: what crosses is an ENVELOPE, serialised
   * with QuickJS's own object format, which carries what a structured clone
   * does. This half answers the page side: `msg` fires at the Worker
   * object, `port` at a bridged MessagePort, `fetch` is performed here on
   * the worker's behalf (the network belongs to this thread), `err` and
   * `log` report.
   *
   * Not every worker can go. The thread's scope has no WebSocket, no
   * indexedDB, no canvas, no Blob -- those live in the page's bindings,
   * which another thread must not touch. A worker whose source so much as
   * names one of them keeps the old same-thread path, which does have them;
   * the scan is a word match on the source, so it errs towards staying
   * here, and the log says which name kept it. The list is deliberately
   * short: a bundle names far more than its worker path uses (the
   * reCAPTCHA library mentions CompressionStream, ReadableStream and
   * requestAnimationFrame, all for the page's side), and a list that
   * rejects those rejects the one worker this was built for.
   */
  var WORKER_THREAD_BLOCKERS = new RegExp('\\b(?:WebSocket|indexedDB|' +
    'IDBKeyRange|OffscreenCanvas|EventSource|createImageBitmap|' +
    'BroadcastChannel|FileReader|FileReaderSync|Blob|WebAssembly|' +
    'SharedArrayBuffer|Atomics|webkitRequestFileSystem)\\b');

  var threadWorkers = {};		/* tid -> WorkerImpl */
  var workerPortSeq = 0;
  var workerTraceBudget = 150;

  function workerTrace(msg) {
    if (workerTraceBudget <= 0) {
      return;
    }
    workerTraceBudget--;
    warn('WORKERT ' + msg);
  }

  /* One envelope, for the trace: kind, port key, ports carried. */
  function workerEnvDesc(env) {
    var d = String(env.t);
    var n = env.ports && env.ports.length;

    if (env.k !== undefined) {
      d += ' k=' + env.k;
    }
    if (env.id !== undefined) {
      d += ' id=' + env.id;
    }
    if (n) {
      d += ' ports=' + env.ports.map(function (p) {
        return p.k + (p.back ? '(back)' : '');
      }).join(',');
    }
    return d;
  }

  function workerShortUrl(w) {
    var u = String(w._url);

    return u.length > 100 ? u.slice(0, 100) + '...' : u;
  }

  /* What the thread's navigator shows: a snapshot of the page's, scalars
   * and the language list only -- and only those Firefox's WorkerNavigator
   * has. vendor, cookieEnabled, webdriver and the rest are Window-only
   * there, and a fingerprint compares the two navigators. */
  function workerInitRecord(w) {
    var nav = global.navigator || {};
    var names = ['userAgent', 'appVersion', 'appName', 'appCodeName',
                 'platform', 'product', 'language', 'hardwareConcurrency',
                 'onLine', 'globalPrivacyControl'];
    var rec = {};
    var inlined = [];
    var i, v, k;

    for (i = 0; i < names.length; i++) {
      try {
        v = nav[names[i]];
      } catch (e) {
        continue;
      }
      if (v === null || v === undefined || typeof v === 'object' ||
          typeof v === 'function') {
        continue;
      }
      rec[names[i]] = v;
    }
    try {
      if (nav.languages) {
        rec.languages = Array.prototype.slice.call(nav.languages)
          .map(function (s) { return String(s); });
      }
    } catch (e) { }

    for (k in (w._inlined || {})) {
      if (Object.prototype.hasOwnProperty.call(w._inlined, k)) {
        inlined.push(k.slice(1));
      }
    }

    return {
      url: resolveWorkerUrl(w._url, (global.location || {}).href),
      name: w._name,
      origin: String(global.origin || ''),
      secure: global.isSecureContext !== false,
      nav: rec,
      inlined: inlined
    };
  }

  WorkerImpl.prototype._spawnThread = function (src) {
    var m, tid, q, i, fixed;

    if (typeof global.__nsWorkerSpawn !== 'function') {
      return false;
    }
    m = WORKER_THREAD_BLOCKERS.exec(String(src));
    if (m !== null) {
      workerTrace('same-thread (' + m[0] + ') ' + workerShortUrl(this));
      return false;
    }
    /* The rewrites the page-thread path asks for (see _run); the natives
     * they call are either QuickJS builtins, which the thread has too, or
     * guarded by typeof. */
    if (typeof global.__nsJsfix === 'function') {
      try {
        fixed = global.__nsJsfix(String(src), String(this._url));
        if (typeof fixed === 'string') {
          src = fixed;
        }
      } catch (e) { }
    }
    try {
      tid = global.__nsWorkerSpawn(workerInitRecord(this), String(src));
    } catch (e) {
      workerTrace('spawn threw ' + describe(e));
      tid = 0;
    }
    if (!tid) {
      return false;
    }
    this._tid = tid;
    this._wports = {};
    threadWorkers[tid] = this;
    workerTrace('thread id=' + tid + ' ' + workerShortUrl(this));

    /* What the page posted while the script was being fetched. */
    q = this._queue;
    this._queue = [];
    for (i = 0; i < q.length; i++) {
      try {
        this._postThread(q[i].data, q[i].ports);
      } catch (e) {
        reportError(e);
      }
    }
    return true;
  };

  WorkerImpl.prototype._postThread = function (data, ports) {
    workerThreadPost(this, { t: 'msg', data: data,
                             ports: workerShipPorts(this, ports) }, 0);
  };

  /* Send an envelope. A value QuickJS will not serialise as it stands (an
   * accessor property, a binding object) gets one more chance as its JSON
   * shape; past that it is the DataCloneError a browser would throw. */
  function workerThreadPost(w, env, tag) {
    var copy;

    if (!w._tid) {
      return false;
    }
    workerTrace('-> ' + w._tid + ' ' + workerEnvDesc(env) +
                (tag ? ' tag=' + tag : ''));
    try {
      return global.__nsWorkerPost(w._tid, env, tag || 0);
    } catch (e) {
      try {
        copy = JSON.parse(JSON.stringify(env));
      } catch (e2) {
        throw new (global.DOMException || Error)(
          "Failed to execute 'postMessage' on 'Worker': " + describe(e),
          'DataCloneError');
      }
      return global.__nsWorkerPost(w._tid, copy, tag || 0);
    }
  }

  /* Ports leaving for a worker thread: keys, with the ports neutered here
   * and their peers left entangled (the MessagePortImpl routes above). A
   * port the worker itself sent us goes back as {back: 1} and is live
   * again over there. */
  function workerShipPorts(w, ports) {
    var out = [];
    var i, p, key;

    for (i = 0; ports && i < ports.length; i++) {
      p = ports[i];
      if (!(p instanceof MessagePortImpl)) {
        continue;
      }
      if (p._wproxy && p._wk && p._wk.w === w) {
        key = p._wk.key;
        delete w._wports[key];
        p._wproxy = false;
        p._wk = null;
        p._shipped = true;
        out.push({ k: key, back: 1 });
        continue;
      }
      if (p._shipped || p._proxy || p._wproxy) {
        warn('worker: a port that already left this document cannot be ' +
             'transferred again');
        continue;
      }
      key = 'm' + (++workerPortSeq);
      p._shipped = true;
      p._wk = { w: w, key: key };
      w._wports[key] = p;
      out.push({ k: key });
    }
    return out;
  }

  function workerLandPorts(w, descs) {
    var out = [];
    var i, d, p;

    if (!descs || typeof descs.length !== 'number' || !w._wports) {
      return out;
    }
    for (i = 0; i < descs.length; i++) {
      d = descs[i];
      if (!d || typeof d.k !== 'string') {
        continue;
      }
      if (d.back) {
        p = w._wports[d.k];
        if (p) {
          delete w._wports[d.k];
          p._shipped = false;
          p._wk = null;
          out.push(p);
        }
        continue;
      }
      p = w._wports[d.k];
      if (!p) {
        p = new MessagePortImpl();
        p._wproxy = true;
        p._wk = { w: w, key: d.k };
        w._wports[d.k] = p;
      }
      out.push(p);
    }
    return out;
  }

  function workerPortSend(wk, data, ports) {
    if (!wk || !wk.w._tid) {
      return;
    }
    workerThreadPost(wk.w, { t: 'port', k: wk.key, data: data,
                             ports: workerShipPorts(wk.w, ports) }, 0);
  }

  /* 'mN' is a port this page shipped: what arrives for it belongs to the
   * peer the page kept. 'wN' is the stand-in for one the worker shipped. */
  function workerPortDeliver(w, key, data, ports) {
    var p = w._wports ? w._wports[key] : null;

    if (p && key.charAt(0) === 'm') {
      p = p._peer;
    }
    if (p) {
      p._deliver(data, ports);
    }
  }

  function workerPortForget(w, key) {
    var p = w._wports ? w._wports[key] : null;

    if (!p) {
      return;
    }
    delete w._wports[key];
    if (key.charAt(0) === 'm') {
      if (p._peer) {
        p._peer._peer = null;
      }
      p._wk = null;
    } else {
      p._wproxy = false;
      p._wk = null;
      p._peer = null;
    }
  }

  function workerThreadDrop(w) {
    var k;

    if (w._wports) {
      for (k in w._wports) {
        if (Object.prototype.hasOwnProperty.call(w._wports, k)) {
          workerPortForget(w, k);
        }
      }
    }
    delete threadWorkers[w._tid];
    w._tid = 0;
    w._wports = null;
  }

  /* A fetch the worker asked for, made here and answered as an envelope.
   * `tag` is non-zero when the worker is blocked on the answer (a sync XHR
   * or a runtime importScripts). */
  function workerFetch(w, env, tag) {
    var init, headers = {}, i, h, p;

    function reply(res) {
      res.t = 'fetchres';
      res.id = env.id;
      if (w._tid && !w._dead) {
        try { workerThreadPost(w, res, tag); } catch (e) { }
      }
    }

    if (env.headers && typeof env.headers.length === 'number') {
      for (i = 0; i < env.headers.length; i++) {
        h = env.headers[i];
        if (h && h.length === 2) {
          headers[h[0]] = headers[h[0]] !== undefined ?
            headers[h[0]] + ', ' + h[1] : String(h[1]);
        }
      }
    }
    init = { method: env.method || 'GET', headers: headers,
             credentials: env.credentials || 'same-origin',
             redirect: env.redirect || 'follow' };
    if (env.body !== null && env.body !== undefined) {
      init.body = env.body;
    }

    try {
      p = global.fetch(resolveWorkerUrl(env.url, w._url), init);
    } catch (e) {
      reply({ error: describe(e) });
      return;
    }
    p.then(function (r) {
      var hdrs = [];

      try {
        r.headers.forEach(function (v, k) { hdrs.push([k, v]); });
      } catch (e) { }
      return r.arrayBuffer().then(function (buf) {
        reply({ status: r.status, statusText: r.statusText, url: r.url,
                redirected: !!r.redirected, headers: hdrs, body: buf });
      });
    }).then(null, function (e) {
      reply({ error: describe(e) });
    });
  }

  /* C calls this with each envelope a worker thread sends. */
  function nsWorkerRecv(tid, env, tag) {
    var w = threadWorkers[tid];

    if (!w || !env || typeof env !== 'object') {
      return;
    }
    if (env.t !== 'log') {
      workerTrace('<- ' + tid + ' ' + workerEnvDesc(env) +
                  (tag ? ' tag=' + tag : ''));
    }
    switch (env.t) {
    case 'msg':
      if (!w._dead) {
        w._fire('message', { data: env.data, origin: '', lastEventId: '',
                             source: null,
                             ports: workerLandPorts(w, env.ports) });
      }
      break;
    case 'port':
      workerPortDeliver(w, String(env.k), env.data,
                        workerLandPorts(w, env.ports));
      break;
    case 'pclose':
      workerPortForget(w, String(env.k));
      break;
    case 'fetch':
      workerFetch(w, env, tag);
      break;
    case 'err':
      warn('worker ' + workerShortUrl(w) + ': ' + env.message +
           ' (' + env.filename + ':' + env.lineno + ')');
      w._fire('error', { message: String(env.message || ''),
                         filename: String(env.filename || ''),
                         lineno: env.lineno | 0, colno: env.colno | 0,
                         error: null });
      break;
    case 'log':
      warn('worker ' + workerShortUrl(w) + ': ' + env.s);
      break;
    case 'closed':
      workerThreadDrop(w);
      w._dead = true;
      break;
    }
  }

  portBridgeExpose('__nsWorkerRecv', nsWorkerRecv);

  def('Worker', WorkerImpl);
})
