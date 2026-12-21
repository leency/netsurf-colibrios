/* ---- Web Locks (navigator.locks) ------------------------------------ *
 *
 * navigator.locks did not exist, so vimeo.com's player bundle died on
 * `navigator.locks.request(...)` -- "cannot read property 'request' of
 * undefined", raised inside a promise nobody caught, which is why it
 * surfaced as an unhandled rejection and killed the rest of that
 * module's initialisation rather than one call.
 *
 * The API exists to coordinate agents that share an origin: tabs,
 * workers, service workers. We have exactly one agent, so no lock is
 * ever contended from outside, and the entire job is to serialise
 * requests WITHIN this document -- while a callback's promise is still
 * pending, the next exclusive request for that name waits. That is
 * precisely what callers use it for (a critical section around a token
 * refresh or a storage write) and it is fully implementable on one
 * thread, so this is a real implementation and not a shape-only stub:
 * ordering, shared/exclusive conflict rules, ifAvailable, steal and
 * AbortSignal all behave.
 *
 * Deviations: clientId is one constant, because there is one client; and
 * query() reports this document's locks only, there being no other
 * document to ask.
 *
 * The accessor on Navigator.prototype is shared by every document of a
 * heap; everything it hands out is not. `LockManager` and `Lock` are
 * globals and a global belongs to ONE realm, and the queue, the manager
 * and the request() closure over `global.Promise` belong to the realm
 * that built them. So the work here is per realm and the only thing
 * "already there" can excuse is re-defining the accessor.
 *
 * Asking `nav.locks` whether to run was asking the wrong object: from
 * the second document onwards it answered through the inherited
 * accessor, the section returned, and this realm was left with neither
 * interface name on its window -- `navigator.locks` worked and
 * `LockManager` was undefined (tests/weblocks.html). Worse, what it
 * answered WITH was the first document's manager, whose request() calls
 * `new global.Promise(...)` in a realm that navigation has since taken
 * apart: by the twentieth document of a sweep that read is undefined and
 * `navigator.locks.request(...)` throws "undefined is not a function" at
 * the caller. The question is whether THIS realm has a manager, which
 * only its own slot can answer.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, markNative = nsk.markNative,
      nsHostProto = nsk.nsHostProto;

  var nav = global.navigator;
  /* This realm's manager. \x01-prefixed keys stay out of every listing,
   * so navigator keeps the empty getOwnPropertyNames() browsers have. */
  var SLOT = '\x01\x01NSK_locks';

  /* A plain read is the own-property test here: the slot is only ever
   * put on a navigator instance, never on the prototype the documents
   * share, so nothing can inherit one. */
  if (!nav || typeof global.Promise !== 'function' ||
      nav[SLOT] !== undefined) {
    return;
  }

  var CLIENT_ID = 'nsclient';

  /* name -> records granted for it, in grant order. */
  var held = Object.create(null);
  /* Every ungranted request, in request order across all names: the
   * spec's fairness rule is queue order, so a stream of shared requests
   * cannot jump -- or starve -- an exclusive one already waiting. */
  var queue = [];
  var draining = false;

  function LockImpl(name, mode) {
    this.name = name;
    this.mode = mode;
  }

  function lockError(name, message) {
    if (typeof global.DOMException === 'function') {
      try {
        return new global.DOMException(message, name);
      } catch (e) { }
    }
    var err = new Error(message);
    err.name = name;
    return err;
  }

  function abortReason(signal) {
    if (signal && signal.reason !== undefined) {
      return signal.reason;
    }
    return lockError('AbortError', 'The operation was aborted.');
  }

  function conflicts(a, b) {
    return a === 'exclusive' || b === 'exclusive';
  }

  /* Grantable when nothing already held for the name conflicts, and no
   * request queued ahead of this one does either. `ahead` is how much of
   * the queue counts as earlier -- the index of a queued entry, or the
   * whole queue for one not yet in it. */
  function grantable(entry, ahead) {
    var list = held[entry.name];
    var i;

    if (list) {
      for (i = 0; i < list.length; i++) {
        if (conflicts(entry.mode, list[i].mode)) {
          return false;
        }
      }
    }
    for (i = 0; i < ahead && i < queue.length; i++) {
      if (queue[i].name === entry.name &&
          conflicts(entry.mode, queue[i].mode)) {
        return false;
      }
    }
    return true;
  }

  function release(rec) {
    var list = held[rec.name];
    var i;

    if (list) {
      for (i = 0; i < list.length; i++) {
        if (list[i] === rec) {
          list.splice(i, 1);
          break;
        }
      }
      if (list.length === 0) {
        delete held[rec.name];
      }
    }
    drain();
  }

  /* Hand the lock to the callback and the callback's promise to the
   * waiting request; release when that settles, however it settles. */
  function grant(entry) {
    var rec = { name: entry.name, mode: entry.mode, entry: entry };
    var result;

    if (!held[entry.name]) {
      held[entry.name] = [];
    }
    held[entry.name].push(rec);

    if (entry.onabort) {
      try {
        entry.signal.removeEventListener('abort', entry.onabort);
      } catch (e) { }
      entry.onabort = null;
    }

    try {
      result = entry.callback(new LockImpl(entry.name, entry.mode));
    } catch (e) {
      release(rec);
      entry.reject(e);
      return;
    }
    global.Promise.resolve(result).then(function (value) {
      release(rec);
      entry.resolve(value);
    }, function (err) {
      release(rec);
      entry.reject(err);
    });
  }

  /* One pass over the queue, granting whatever has become grantable.
   * Re-entrant by design: a callback may request more locks, and
   * release() drains again, so the flag keeps one loop in charge and the
   * restart picks up anything the callback queued. */
  function drain() {
    var i = 0;

    if (draining) {
      return;
    }
    draining = true;
    try {
      while (i < queue.length) {
        if (grantable(queue[i], i)) {
          grant(queue.splice(i, 1)[0]);
          i = 0;
        } else {
          i++;
        }
      }
    } finally {
      draining = false;
    }
  }

  function request(name, options, callback) {
    if (typeof options === 'function') {
      callback = options;
      options = undefined;
    }
    options = options || {};

    var mode = options.mode === undefined ? 'exclusive'
                                          : String(options.mode);
    var ifAvailable = !!options.ifAvailable;
    var steal = !!options.steal;
    var signal = options.signal;

    /* Everything below rejects rather than throws, including the
     * argument checks the spec words as IDL conversions: the callers are
     * `await navigator.locks.request(...)`, and a synchronous throw out
     * of an awaited call is the one shape they do not handle. */
    return new global.Promise(function (resolve, reject) {
      var entry, list, i, r;

      if (name === undefined || typeof callback !== 'function') {
        throw new TypeError('locks.request() wants a name and a callback');
      }
      name = String(name);
      if (mode !== 'exclusive' && mode !== 'shared') {
        throw new TypeError('invalid lock mode: ' + mode);
      }
      /* Reserved for the API's own future use, and the one name the
       * spec singles out. */
      if (name.charAt(0) === '-') {
        throw lockError('NotSupportedError',
                        'lock names cannot start with "-"');
      }
      if (steal && ifAvailable) {
        throw lockError('NotSupportedError',
                        'steal and ifAvailable are mutually exclusive');
      }
      if (steal && mode !== 'exclusive') {
        throw lockError('NotSupportedError',
                        'steal requires an exclusive lock');
      }
      if (signal && (steal || ifAvailable)) {
        throw lockError('NotSupportedError',
                        'signal cannot be combined with steal or ' +
                        'ifAvailable');
      }
      if (signal && signal.aborted) {
        reject(abortReason(signal));
        return;
      }

      entry = { name: name, mode: mode, callback: callback,
                resolve: resolve, reject: reject, signal: signal,
                onabort: null };

      /* steal: every holder loses the lock at once, and each learns
       * about it the only way it can -- its request promise rejects. */
      if (steal) {
        list = held[name];
        delete held[name];
        if (list) {
          for (i = 0; i < list.length; i++) {
            list[i].entry.reject(lockError('AbortError',
                                           'The lock was stolen.'));
          }
        }
      }

      /* ifAvailable: no queueing, ever. Anything queued for the name
       * counts as "not available", or a caller polling with it would
       * overtake a request already waiting. */
      if (ifAvailable && !grantable(entry, queue.length)) {
        try {
          r = callback(null);
        } catch (e) {
          reject(e);
          return;
        }
        global.Promise.resolve(r).then(resolve, reject);
        return;
      }

      if (signal) {
        entry.onabort = function () {
          var at = queue.indexOf(entry);

          /* Aborting a granted lock is a no-op: the callback is running
           * and only its own promise can end it. */
          if (at >= 0) {
            queue.splice(at, 1);
            reject(abortReason(signal));
          }
        };
        try {
          signal.addEventListener('abort', entry.onabort);
        } catch (e) {
          entry.onabort = null;
        }
      }

      queue.push(entry);
      drain();
    });
  }

  function query() {
    return new global.Promise(function (resolve) {
      var out = { held: [], pending: [] };
      var name, list, i;

      for (name in held) {
        list = held[name];
        for (i = 0; i < list.length; i++) {
          out.held.push({ name: name, mode: list[i].mode,
                          clientId: CLIENT_ID });
        }
      }
      for (i = 0; i < queue.length; i++) {
        out.pending.push({ name: queue[i].name, mode: queue[i].mode,
                           clientId: CLIENT_ID });
      }
      resolve(out);
    });
  }

  /* Neither interface is constructible; both are named so that a
   * "not a function" carries the interface name. */
  var LockManager = function LockManager() {
    throw new TypeError('Illegal constructor');
  };
  LockManager.prototype.request = markNative(request);
  LockManager.prototype.query = markNative(query);

  var Lock = function Lock() {
    throw new TypeError('Illegal constructor');
  };
  Lock.prototype = LockImpl.prototype;
  LockImpl.prototype.constructor = Lock;

  var manager = Object.create(LockManager.prototype);

  try {
    /* The manager goes under the \x01-prefixed key on this navigator and
     * is served by an accessor on Navigator.prototype -- an own `locks`
     * would show in Object.getOwnPropertyNames(navigator). The getter
     * reads the slot of whatever navigator it is called on and closes
     * over nothing but the key, so the copy a later document installs
     * over it behaves identically and a document that is gone leaves
     * nothing of itself behind on the shared prototype. */
    Object.defineProperty(nav, SLOT,
                          { value: manager, configurable: true,
                            writable: true });
    var locksGet = markNative(function () {
      return this ? this[SLOT] : undefined;
    });
    Object.defineProperty(locksGet, 'name', { value: 'get locks' });
    Object.defineProperty(nsHostProto(nav), 'locks',
                          { get: locksGet, configurable: true,
                            enumerable: true });
  } catch (e) {
    try { nav.locks = manager; } catch (e2) { }
  }

  def('LockManager', LockManager);
  def('Lock', Lock);
})
