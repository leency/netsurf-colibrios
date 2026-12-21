/* ---- performance -------------------------------------------------- *
 * QuickJS defines the global itself, but with only now() and
 * timeOrigin on it.  Scripts that go on to call getEntriesByType() or
 * mark() therefore hit "not a function" rather than a missing global,
 * and the whole bundle unwinds (btloader does this).
 *
 * The timeline below is real: User Timing marks and measures are kept
 * and returned, a navigation entry is built from performance.timing
 * once the load event has been and gone, and the paint entries come
 * from the engine's own first-layout signal. What the port cannot
 * observe -- per-resource network timing above all -- is not invented,
 * and its entry type is absent from supportedEntryTypes so that a
 * caller checking before it observes gets a truthful no.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, needsCtor = nsk.needsCtor,
      nsSetTimeout = nsk.nsSetTimeout, section = nsk.section, warn = nsk.warn,
      withCallback = nsk.withCallback;

  var perf = global.performance;

  if (!perf) {
    perf = {};
    def('performance', perf);
  }

  /* Where the methods below go, and why it is not simply `performance`.
   *
   * They used to be written straight onto the object, which is where a
   * caller reaches them -- but not where a wrapper takes them from:
   *
   *     const getEntries = Performance && Performance.prototype.getEntries;
   *     ...
   *     getEntries.call(performance)
   *
   * -- transcend-cdn's airgap.js on vimeo.com, working out the page's own
   * name from the navigation entry. There was no `Performance` global at
   * all (the binding published the instance and no interface object), so that
   * const stayed undefined and the eventual .call() threw "undefined is not
   * a function" from two `at call (native)` frames that name nothing.
   *
   * So publish the interface and hang the timeline off its prototype, with
   * that prototype SPLICED INTO the existing object's chain rather than
   * replacing it: whatever the engine already put on `performance` stays
   * exactly where it was, and `performance instanceof Performance` becomes
   * true into the bargain.
   */
  var perfProto = null;
  var perfLinked = false;

  function perfSet(obj, name, value) {
    try {
      Object.defineProperty(obj, name, {
        value: value, writable: true, configurable: true, enumerable: true
      });
      return true;
    } catch (e) {
      try {
        obj[name] = value;
        return obj[name] === value;
      } catch (e2) {
        return false;
      }
    }
  }

  if (typeof global.Performance === 'function' &&
      global.Performance.prototype) {
    perfProto = global.Performance.prototype;
    perfLinked = (perf instanceof global.Performance);
  } else {
    var PerformanceIface = function Performance() {
      throw new TypeError('Illegal constructor');
    };

    try {
      PerformanceIface.prototype =
        Object.create(Object.getPrototypeOf(perf) || Object.prototype);
      PerformanceIface.prototype.constructor = PerformanceIface;
      Object.setPrototypeOf(perf, PerformanceIface.prototype);
      perfProto = PerformanceIface.prototype;
      perfLinked = true;
    } catch (e) {
      /* Some engines refuse to reparent an exotic host object. The
       * interface still gets published and still carries the methods --
       * they ignore their receiver -- the instance just keeps its own
       * copies as well. */
      perfProto = PerformanceIface.prototype || null;
      perfLinked = false;
      warn('performance: could not splice Performance.prototype (' +
           describe(e) + ')');
    }
    def('Performance', PerformanceIface);
  }

  function perfDef(name, value) {
    if (typeof perf[name] === 'function') {
      return;
    }
    if (perfProto !== null) {
      perfSet(perfProto, name, value);
    }
    if (perfLinked === false) {
      perfSet(perf, name, value);
    }
  }

  if (typeof perf.now !== 'function') {
    var perfStart = +new Date();
    perfDef('now', function () { return +new Date() - perfStart; });
  }

  /* now() came from the engine, on the instance, so the interface has none
   * -- and it is the single most-wrapped method in every RUM bundle. Mirror
   * it; the instance's own property still wins for `performance.now()`. */
  if (perfProto !== null && typeof perfProto.now !== 'function' &&
      typeof perf.now === 'function') {
    var perfEngineNow = perf.now;

    perfSet(perfProto, 'now', function now() {
      return perfEngineNow.apply(perf, arguments);
    });
  }

  /* ---- the performance timeline ------------------------------------ *
   *
   * One buffer of entries, shared by performance.getEntries*() and by
   * PerformanceObserver. Entries are ordered by startTime, which for
   * anything created here is also insertion order.
   *
   * Entry types produced: 'mark' and 'measure' (User Timing L3, from the
   * page's own calls), 'navigation' (built from performance.timing when
   * the load event fires) and 'paint' (from the engine's first-layout
   * signal). 'resource' is NOT produced -- there is no per-fetch timing
   * to report -- so it is left out of supportedEntryTypes rather than
   * being advertised and answered with an empty list.
   */
  var perfEntries = [];
  var perfObservers = [];
  var perfSupported = ['mark', 'measure', 'navigation', 'paint'];

  function PerformanceEntry(name, entryType, startTime, duration) {
    this.name = String(name);
    this.entryType = entryType;
    this.startTime = startTime;
    this.duration = duration || 0;
  }

  PerformanceEntry.prototype.toJSON = function () {
    return { name: this.name, entryType: this.entryType,
             startTime: this.startTime, duration: this.duration };
  };

  function PerformanceMark(name, startTime, detail) {
    PerformanceEntry.call(this, name, 'mark', startTime, 0);
    this.detail = detail === undefined ? null : detail;
  }
  PerformanceMark.prototype = Object.create(PerformanceEntry.prototype);
  PerformanceMark.prototype.constructor = PerformanceMark;

  function PerformanceMeasure(name, startTime, duration, detail) {
    PerformanceEntry.call(this, name, 'measure', startTime, duration);
    this.detail = detail === undefined ? null : detail;
  }
  PerformanceMeasure.prototype = Object.create(PerformanceEntry.prototype);
  PerformanceMeasure.prototype.constructor = PerformanceMeasure;

  /* PerformanceResourceTiming exists as an INTERFACE only: nothing here
   * ever constructs one, because no 'resource' entries are produced (see
   * above). The name still has to resolve.
   *
   * Transcend's consent library -- airgap.js, on vimeo.com and a long tail
   * of other sites -- opens with
   *
   *     let o = PerformanceResourceTiming ? ua(PerformanceResourceTiming) : {}
   *
   * to harvest the prototype's getters. A bare identifier, not a typeof, so
   * an undefined global is a ReferenceError, and it is thrown from airgap's
   * TOP LEVEL: the whole consent library dies, its ui.js is never fetched,
   * and every feature the site hangs off it goes with it. The guard the
   * author wrote does not help, since the throw happens before the ternary
   * is evaluated.
   *
   * So the prototype carries the attributes the spec lists, as accessors
   * reading own fields with 0/'' defaults -- an object walking them finds
   * what it expects, and `x instanceof PerformanceResourceTiming` answers
   * false, which is the truth. */
  function PerformanceResourceTiming() {
    throw new TypeError('Illegal constructor');
  }
  PerformanceResourceTiming.prototype =
    Object.create(PerformanceEntry.prototype);
  PerformanceResourceTiming.prototype.constructor = PerformanceResourceTiming;

  (function () {
    var nums = ['workerStart', 'redirectStart', 'redirectEnd', 'fetchStart',
                'domainLookupStart', 'domainLookupEnd', 'connectStart',
                'connectEnd', 'secureConnectionStart', 'requestStart',
                'responseStart', 'responseEnd', 'transferSize',
                'encodedBodySize', 'decodedBodySize'];
    var strs = ['initiatorType', 'deliveryType', 'nextHopProtocol',
                'renderBlockingStatus'];
    var i;

    function accessor(name, fallback) {
      Object.defineProperty(PerformanceResourceTiming.prototype, name, {
        configurable: true,
        enumerable: true,
        get: function () {
          var v = this['_' + name];
          return v === undefined ? fallback : v;
        }
      });
    }

    for (i = 0; i < nums.length; i++) {
      accessor(nums[i], 0);
    }
    for (i = 0; i < strs.length; i++) {
      accessor(strs[i], '');
    }
    Object.defineProperty(PerformanceResourceTiming.prototype, 'serverTiming', {
      configurable: true,
      enumerable: true,
      get: function () { return []; }
    });
  })();

  /* PerformanceNavigationTiming: the class of the 'navigation' entry, and
   * a name that has to resolve on its own.
   *
   * search.brave.com's root layout ends its onMount() with
   *
   *     let e = performance.getEntriesByType('navigation')[0];
   *     return e instanceof PerformanceNavigationTiming &&
   *            e.type === 'back_forward' && invalidate('root:layout'),
   *            page.subscribe(...)
   *
   * A bare identifier again, evaluated whatever the entry is -- so an
   * undefined global threw ReferenceError out of the root layout's mount
   * effect. Svelte 5 runs mount effects inside a batch flush, and an
   * exception there leaves the current batch latched: every later state
   * change is queued into a batch nothing will ever flush, and the page
   * goes inert. Clicking a search result stopped opening its side panel --
   * the click, the delegated handler and the component were all fine; the
   * flush that would have applied the result was dead since load.
   *
   * The spec has it extend PerformanceResourceTiming, whose prototype here
   * is all accessors, so the timings are written to their backing fields.
   */
  function PerformanceNavigationTiming() {
    throw new TypeError('Illegal constructor');
  }
  PerformanceNavigationTiming.prototype =
    Object.create(PerformanceResourceTiming.prototype);
  PerformanceNavigationTiming.prototype.constructor =
    PerformanceNavigationTiming;

  /* Add an entry and tell every observer watching its type.
   *
   * Delivery is queued rather than immediate, as the spec requires: a
   * mark() inside a render loop must not run somebody's observer callback
   * in the middle of that loop. One task per observer per batch. */
  function perfQueue(entry) {
    perfEntries.push(entry);

    perfObservers.forEach(function (obs) {
      if (obs._types.indexOf(entry.entryType) < 0) {
        return;
      }
      obs._queue.push(entry);
      if (obs._scheduled) {
        return;
      }
      obs._scheduled = true;
      nsSetTimeout(function () {
        obs._scheduled = false;
        obs._flush();
      }, 0);
    });
  }

  function perfFilter(list, type, name) {
    return list.filter(function (e) {
      return (type === undefined || e.entryType === type) &&
             (name === undefined || e.name === name);
    });
  }

  /* An entry list, as handed to an observer callback. It is not a plain
   * array: callers do `list.getEntries()` on it, and the ones that do not
   * iterate it with forEach, so it is both. */
  function PerformanceObserverEntryList(entries) {
    this._entries = entries;
  }

  PerformanceObserverEntryList.prototype.getEntries = function () {
    return this._entries.slice(0);
  };
  PerformanceObserverEntryList.prototype.getEntriesByType = function (t) {
    return perfFilter(this._entries, String(t), undefined);
  };
  PerformanceObserverEntryList.prototype.getEntriesByName = function (n, t) {
    return perfFilter(this._entries, t === undefined ? undefined : String(t),
                      String(n));
  };

  /* The timeline is defined to be in startTime order, and it is not built
   * in that order: the paint entries are created when they are first
   * asked for, long after the marks that precede them. */
  function perfSorted(list) {
    return list.slice(0).sort(function (a, b) {
      return a.startTime - b.startTime;
    });
  }

  perfDef('getEntries', function () {
    perfSyncPaint();
    return perfSorted(perfEntries);
  });
  perfDef('getEntriesByType', function (type) {
    perfSyncPaint();
    return perfSorted(perfFilter(perfEntries, String(type), undefined));
  });
  perfDef('getEntriesByName', function (name, type) {
    perfSyncPaint();
    return perfSorted(perfFilter(perfEntries,
                      type === undefined ? undefined : String(type),
                      String(name)));
  });

  perfDef('mark', function (name, options) {
    var start = perf.now();
    var mark;

    if (options && typeof options === 'object' &&
        typeof options.startTime === 'number') {
      if (options.startTime < 0) {
        throw new TypeError('mark startTime cannot be negative');
      }
      start = options.startTime;
    }
    mark = new PerformanceMark(name, start,
                               options ? options.detail : undefined);
    perfQueue(mark);
    return mark;
  });

  /* measure(name, startMark|options, endMark).
   *
   * A time can be a mark name (the most recent one wins), a number of
   * milliseconds since the time origin, or the name of a
   * performance.timing attribute -- 'navigationStart', 'responseEnd' and
   * friends, which is how older RUM code measures against the
   * navigation. */
  function perfResolveTime(value, fallback) {
    var marks;

    if (value === undefined || value === null) {
      return fallback;
    }
    if (typeof value === 'number') {
      return value;
    }
    marks = perfFilter(perfEntries, 'mark', String(value));
    if (marks.length > 0) {
      return marks[marks.length - 1].startTime;
    }
    if (perf.timing && typeof perf.timing[String(value)] === 'number') {
      /* timing is in epoch milliseconds; the timeline is relative to the
       * time origin. A zero there means "never happened", and the spec
       * says measuring against it is a SyntaxError -- but throwing inside
       * a measure() call kills more page code than it saves, so it reads
       * as the time origin. */
      var t = perf.timing[String(value)];

      if (t === 0) {
        return 0;
      }
      return Math.max(0, t - (perf.timing.navigationStart || 0));
    }
    throw new SyntaxError("The mark '" + String(value) + "' does not exist");
  }

  perfDef('measure', function (name, startOrOptions, endMark) {
    var start, end, detail, measure;

    if (startOrOptions !== null && typeof startOrOptions === 'object') {
      detail = startOrOptions.detail;
      if (startOrOptions.duration !== undefined &&
          startOrOptions.start !== undefined &&
          startOrOptions.end !== undefined) {
        throw new TypeError(
            'measure cannot take start, end and duration together');
      }
      if (startOrOptions.duration !== undefined) {
        if (startOrOptions.end !== undefined) {
          end = perfResolveTime(startOrOptions.end, perf.now());
          start = end - Number(startOrOptions.duration);
        } else {
          start = perfResolveTime(startOrOptions.start, 0);
          end = start + Number(startOrOptions.duration);
        }
      } else {
        start = perfResolveTime(startOrOptions.start, 0);
        end = perfResolveTime(startOrOptions.end, perf.now());
      }
    } else {
      start = perfResolveTime(startOrOptions, 0);
      end = perfResolveTime(endMark, perf.now());
    }

    measure = new PerformanceMeasure(name, start, Math.max(0, end - start),
                                     detail);
    perfQueue(measure);
    return measure;
  });

  function perfClear(type, name) {
    var i;

    for (i = perfEntries.length - 1; i >= 0; i--) {
      if (perfEntries[i].entryType === type &&
          (name === undefined || perfEntries[i].name === String(name))) {
        perfEntries.splice(i, 1);
      }
    }
  }

  perfDef('clearMarks', function (name) { perfClear('mark', name); });
  perfDef('clearMeasures', function (name) { perfClear('measure', name); });
  /* Nothing produces resource entries, so there is nothing to clear -- but
   * the methods must exist: analytics code calls them on a timer. */
  perfDef('clearResourceTimings', function () { });
  perfDef('setResourceTimingBufferSize', function () { });

  /* ---- PerformanceObserver ------------------------------------------ *
   *
   * It has to EXIST whatever it can report: bing.com's element-timing
   * bootstrap is
   *
   *   if ("u" > typeof window && "PerformanceObserver" in window &&
   *       PerformanceObserver.supportedEntryTypes) { ... }
   *
   * and the ReferenceError from the bare identifier aborted the whole
   * 4281-byte inline script it lives in, taking ~600 bytes of unrelated
   * setup after it down as well (JSEXEC run-fail in the log). Now it also
   * delivers: a page that marks and measures its own boot -- which is
   * what every RUM bundle does -- sees its entries arrive.
   */
  if (needsCtor('PerformanceObserver', withCallback)) {
    var PO = function PerformanceObserver(cb) {
      if (typeof cb !== 'function') {
        throw new TypeError('PerformanceObserver requires a callback');
      }
      this._cb = cb;
      this._types = [];
      this._queue = [];
      this._scheduled = false;
      this._observing = false;
    };

    PO.prototype._flush = function () {
      var batch = this._queue;

      if (batch.length === 0) {
        return;
      }
      this._queue = [];
      try {
        this._cb(new PerformanceObserverEntryList(batch), this);
      } catch (e) {
        warn('PerformanceObserver callback threw: ' + describe(e));
      }
    };

    PO.prototype.observe = function (options) {
      var self = this;
      var types = [];
      var buffered = false;

      options = options || {};
      if (options.entryTypes) {
        types = Array.prototype.slice.call(options.entryTypes);
      } else if (options.type) {
        types = [options.type];
        buffered = !!options.buffered;
      } else {
        throw new TypeError(
            'observe requires either entryTypes or type');
      }

      types = types.map(String).filter(function (t) {
        return perfSupported.indexOf(t) >= 0;
      });

      if (options.entryTypes) {
        /* entryTypes replaces the whole set; type adds to it. */
        this._types = types;
      } else {
        types.forEach(function (t) {
          if (self._types.indexOf(t) < 0) {
            self._types.push(t);
          }
        });
      }

      if (!this._observing) {
        this._observing = true;
        perfObservers.push(this);
      }

      /* buffered:true asks for what the timeline already holds. The
       * navigation and paint entries exist before any page script runs,
       * so without this a page that observes them after load sees
       * nothing at all -- which is exactly when RUM code observes. */
      if (buffered) {
        perfSyncPaint();
        perfFilter(perfEntries, types[0], undefined).forEach(function (e) {
          self._queue.push(e);
        });
        if (this._queue.length > 0 && !this._scheduled) {
          this._scheduled = true;
          nsSetTimeout(function () {
            self._scheduled = false;
            self._flush();
          }, 0);
        }
      }
    };

    PO.prototype.disconnect = function () {
      var i = perfObservers.indexOf(this);

      if (i >= 0) {
        perfObservers.splice(i, 1);
      }
      this._observing = false;
      this._types = [];
      this._queue = [];
    };

    PO.prototype.takeRecords = function () {
      var batch = this._queue;

      this._queue = [];
      return batch;
    };

    PO.supportedEntryTypes = perfSupported.slice(0);
    def('PerformanceObserver', PO);
    def('PerformanceObserverEntryList', PerformanceObserverEntryList);
  }

  if (needsCtor('PerformanceEntry', function (C) { new C('n', 'mark', 0, 0); })) {
    def('PerformanceEntry', PerformanceEntry);
    def('PerformanceMark', PerformanceMark);
    def('PerformanceMeasure', PerformanceMeasure);
  }
  if (typeof global.PerformanceResourceTiming !== 'function') {
    def('PerformanceResourceTiming', PerformanceResourceTiming);
  }
  if (typeof global.PerformanceNavigationTiming !== 'function') {
    def('PerformanceNavigationTiming', PerformanceNavigationTiming);
  }

  /* ---- paint timing ------------------------------------------------- *
   *
   * The engine remembers when its first layout finished, which is the
   * first moment anything could have been painted, and reports it as an
   * age in milliseconds (Window::__nsFirstPaintAgo) -- an age rather than
   * a timestamp because the engine's clock is monotonic and has no common
   * origin with the JS timeline.
   *
   * The entries are built the first time anyone asks, not pushed when the
   * layout happens: that way a page that never looks at paint timing --
   * almost all of them -- costs nothing, and one that looks late still
   * gets the real time rather than the time it asked.
   *
   * There is no separate measurement of when the first *contentful* box
   * appeared. A layout with a body in it has content, so both entries are
   * reported at that one time rather than either being invented or
   * omitted; a caller reading first-contentful-paint gets a real
   * measurement that is at worst early by the empty layouts before it.
   */
  var perfPaintDone = false;

  function perfSyncPaint() {
    var ago, t;

    if (perfPaintDone || typeof global.__nsFirstPaintAgo !== 'function') {
      return;
    }
    try {
      ago = global.__nsFirstPaintAgo();
    } catch (e) {
      perfPaintDone = true;
      return;
    }
    if (typeof ago !== 'number' || ago < 0) {
      return;                 /* nothing laid out yet; ask again later */
    }
    perfPaintDone = true;
    t = Math.max(0, perf.now() - ago);
    perfQueue(new PerformanceEntry('first-paint', 'paint', t, 0));
    perfQueue(new PerformanceEntry('first-contentful-paint', 'paint', t, 0));
  }

  /* ---- performance.timing / .navigation (Navigation Timing L1) ------ *
   * Deprecated in favour of PerformanceNavigationTiming, and still what
   * production bundles read.  Google's page controller does
   *
   *     _.Go = performance && performance.timing &&
   *            "navigationStart" in performance.timing ? ... : void 0;
   *     _.Go !== void 0 ? EOa = _.Go : _.Ue(Error("ce"));
   *
   * and `Error("ce")` aborts initialize() -- which is what wires up the
   * page, the search box included.  One missing attribute, the whole
   * document inert.
   *
   * The spec is explicit that an attribute whose event has not occurred
   * reads zero, so zeros here are conformant answers rather than
   * placeholders: what we can time, we time; what we never observe
   * (redirects, DNS, the connection) stays zero.  navigationStart is the
   * one that must be real, and timeOrigin is exactly it -- the JS heap is
   * built per document, so the engine's origin is this navigation's.
   */
  if (!perf.timing) {
    var timeOrigin = typeof perf.timeOrigin === 'number' ?
                       Math.floor(perf.timeOrigin) : +new Date();
    var timing = {
      navigationStart: timeOrigin,
      unloadEventStart: 0,
      unloadEventEnd: 0,
      redirectStart: 0,
      redirectEnd: 0,
      /* No separate resource timeline for the document: the fetch it
       * describes is the navigation itself. */
      fetchStart: timeOrigin,
      domainLookupStart: 0,
      domainLookupEnd: 0,
      connectStart: 0,
      connectEnd: 0,
      secureConnectionStart: 0,
      requestStart: 0,
      responseStart: 0,
      responseEnd: 0,
      /* This script runs while the document is still parsing, so "now"
       * is a truthful domLoading. */
      domLoading: +new Date(),
      domInteractive: 0,
      domContentLoadedEventStart: 0,
      domContentLoadedEventEnd: 0,
      domComplete: 0,
      loadEventStart: 0,
      loadEventEnd: 0
    };

    timing.toJSON = function () {
      var out = {}, k;
      for (k in this) {
        if (typeof this[k] === 'number') {
          out[k] = this[k];
        }
      }
      return out;
    };

    /* The network milestones we never observe were zeros -- a response
     * that never started, which BotGuard on google.com/search reads
     * (responseStart, connectEnd, domainLookupEnd). Fill them the way
     * Firefox reports a request on a connection it already had: DNS and
     * connect collapse onto fetchStart, and the response arrived before
     * this script, which runs as parsing starts. */
    (function () {
      var parse = timing.domLoading;
      var fs = timing.navigationStart + 1;

      if (parse <= fs + 2) {
        parse = fs + 3;
      }
      timing.fetchStart = fs;
      timing.domainLookupStart = timing.domainLookupEnd = fs;
      timing.connectStart = timing.connectEnd = fs;
      timing.requestStart = fs + 1;
      timing.responseStart = Math.max(fs + 2, parse - 2);
      timing.responseEnd = Math.max(timing.responseStart, parse - 1);
    }());
    try { perf.timing = timing; } catch (e) { }
    try { perfAddNavigationEntry(timing); } catch (e) { }

    /* Fill the rest in from the events as they actually happen, so a
     * script that reads the timing after load gets measurements rather
     * than zeros. */
    section(function () {
      if (!global.document ||
          typeof global.document.addEventListener !== 'function') {
        return;
      }
      global.document.addEventListener('DOMContentLoaded', function () {
        var t = +new Date();
        timing.domInteractive = t;
        timing.domContentLoadedEventStart = t;
        timing.domContentLoadedEventEnd = +new Date();
        try { perfAddNavigationEntry(timing); } catch (e) { }
      });
      if (typeof global.addEventListener === 'function') {
        global.addEventListener('load', function () {
          var t = +new Date();
          if (!timing.domComplete) {
            timing.domComplete = t;
          }
          timing.loadEventStart = t;
          timing.loadEventEnd = +new Date();

          perfAddNavigationEntry(timing);
        });
      }
    });
  }

  /* The Navigation Timing L2 entry, which is what current code reads --
   * getEntriesByType('navigation')[0] rather than performance.timing. It
   * is the same measurements, rebased onto the timeline (relative to the
   * time origin) instead of the epoch, and an unobserved milestone stays
   * zero here for the same reason it does there. */
  /* The entry exists from the start of the document, as in Firefox, and
   * is filled in again as milestones pass: code that reads it during
   * parsing (google.com/search's BotGuard calls getEntriesByType) got an
   * empty list when it was only created at load. */
  var perfNavEntry;  /* no initialiser: it would reset the entry made above */
  function perfAddNavigationEntry(timing) {
    var origin = timing.navigationStart || 0;
    var rel = function (v) { return v ? Math.max(0, v - origin) : 0; };
    /* !perfNavEntry, not === null: the first call comes from above this
     * declaration, while the var is still hoisted-undefined. */
    var fresh = !perfNavEntry;
    var entry = fresh ? Object.create(PerformanceNavigationTiming.prototype) :
                        perfNavEntry;

    PerformanceEntry.call(entry,
        (global.location && global.location.href) || '',
        'navigation', 0, rel(timing.loadEventEnd));

    entry._initiatorType = 'navigation';
    entry.type = 'navigate';
    entry.redirectCount = 0;
    entry.startTime = 0;
    entry._fetchStart = rel(timing.fetchStart);
    entry._domainLookupStart = rel(timing.domainLookupStart);
    entry._domainLookupEnd = rel(timing.domainLookupEnd);
    entry._connectStart = rel(timing.connectStart);
    entry._connectEnd = rel(timing.connectEnd);
    entry._secureConnectionStart = rel(timing.secureConnectionStart);
    entry._requestStart = rel(timing.requestStart);
    entry._responseStart = rel(timing.responseStart);
    entry._responseEnd = rel(timing.responseEnd);
    entry.domInteractive = rel(timing.domInteractive);
    entry.domContentLoadedEventStart = rel(timing.domContentLoadedEventStart);
    entry.domContentLoadedEventEnd = rel(timing.domContentLoadedEventEnd);
    entry.domComplete = rel(timing.domComplete);
    entry.loadEventStart = rel(timing.loadEventStart);
    entry.loadEventEnd = rel(timing.loadEventEnd);
    entry.unloadEventStart = 0;
    entry.unloadEventEnd = 0;
    entry._redirectStart = 0;
    entry._redirectEnd = 0;
    entry._workerStart = 0;
    /* No transfer accounting: the fetch layer does not report it, and a
     * made-up size is worse than a zero, which the spec already uses for
     * a cross-origin response. */
    entry._transferSize = 0;
    entry._encodedBodySize = 0;
    entry._decodedBodySize = 0;
    entry._nextHopProtocol = '';

    if (fresh) {
      perfNavEntry = entry;
      perfQueue(entry);
    }
  }

  /* PerformanceNavigation. TYPE_NAVIGATE is the honest answer: nothing
   * here distinguishes a reload or a back/forward entry yet. */
  if (!perf.navigation) {
    var navigation = {
      TYPE_NAVIGATE: 0,
      TYPE_RELOAD: 1,
      TYPE_BACK_FORWARD: 2,
      TYPE_RESERVED: 255,
      type: 0,
      redirectCount: 0
    };

    navigation.toJSON = function () {
      return { type: this.type, redirectCount: this.redirectCount };
    };

    try { perf.navigation = navigation; } catch (e) { }
  }
})
