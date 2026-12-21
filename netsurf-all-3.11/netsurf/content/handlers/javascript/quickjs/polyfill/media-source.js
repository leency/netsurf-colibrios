/* ---- Media Source Extensions ---------------------------------------- *
 *
 * MediaSource, SourceBuffer, SourceBufferList, and the object URL that
 * ties a MediaSource to a <video>. The frames are kept and decoded in C
 * (window.nsMse, Window.bnd -> image/video_mse.c -> lib/ffmod.dll); what
 * is here is the part of the spec that is state and events: readyState,
 * `updating`, the queued updatestart/update/updateend, sourceopen on
 * attach, and the InvalidStateError checks. A player's state machine is
 * built on exactly those, and one that sees them out of order stops.
 *
 * The element is attached through its src. createObjectURL hands out a
 * blob: URL, box construction fetches it like any other src,
 * fetchers/blob.c answers with an empty video/mp4, and the video content
 * that makes finds the MediaSource by the URL. So `video.src = url` still
 * goes through the native setter; only the bookkeeping is added around it.
 *
 * Fragmented MP4 with H.264 and AAC or MP3 only, which isTypeSupported()
 * says: YouTube, hls.js, dash.js and Shaka all pick that once WebM, VP9
 * and Opus are refused.
 */
(function (global, nsk) {
  "use strict";
  var nsTagAs = nsk.nsTagAs;

  var MP, SB, MS, SBL, VP;
  var registry = {};

  if (typeof global.nsMse !== 'function' ||
      typeof global.HTMLMediaElement !== 'function' ||
      typeof global.URL !== 'function') {
    return;
  }
  MP = global.HTMLMediaElement.prototype;

  /* The native method wants all nine arguments, every time. */
  function mse(op, a, b, c, d, e, f, g, h) {
    return global.nsMse(op, a, b, c, d, e, f, g, h);
  }

  function log(s) {
    try { console.log('NSMSE ' + s); } catch (e) { /* - */ }
  }

  function domError(name, msg) {
    var e;

    try {
      e = new global.DOMException(msg, name);
    } catch (x) {
      e = new Error(msg);
      e.name = name;
    }
    return e;
  }

  function later(fn) {
    global.setTimeout(fn, 0);
  }

  function report(e) {
    try {
      if (typeof global.reportError === 'function') {
        global.reportError(e);
      } else {
        log('handler threw: ' + e);
      }
    } catch (x) { /* - */ }
  }

  /* An event target of our own: the native EventTarget's methods only
   * work on native objects. Branded as one for `instanceof`. */
  function Target() { }
  Target.prototype = (global.EventTarget && global.EventTarget.prototype) ?
    Object.create(global.EventTarget.prototype) : {};

  function def(proto, name, value) {
    Object.defineProperty(proto, name, {
      value: value, writable: true, configurable: true, enumerable: false
    });
  }

  function prop(proto, name, get, set) {
    Object.defineProperty(proto, name, {
      get: get, set: set, configurable: true, enumerable: true
    });
  }

  def(Target.prototype, 'addEventListener', function (type, fn, opts) {
    var l, i;

    if (fn === null || fn === undefined) {
      return;
    }
    if (!this._nsl) {
      def(this, '_nsl', {});
    }
    l = this._nsl[type] || (this._nsl[type] = []);
    for (i = 0; i < l.length; i++) {
      if (l[i].fn === fn) {
        return;
      }
    }
    l.push({ fn: fn, once: !!(opts && typeof opts === 'object' &&
                              opts.once) });
  });

  def(Target.prototype, 'removeEventListener', function (type, fn) {
    var l = this._nsl && this._nsl[type];
    var i;

    if (!l) {
      return;
    }
    for (i = 0; i < l.length; i++) {
      if (l[i].fn === fn) {
        l.splice(i, 1);
        return;
      }
    }
  });

  def(Target.prototype, 'dispatchEvent', function (ev) {
    var l = this._nsl && this._nsl[ev.type];
    var h = this['on' + ev.type];
    var i, x;

    if (typeof h === 'function') {
      try { h.call(this, ev); } catch (e1) { report(e1); }
    }
    if (l) {
      l = l.slice();
      for (i = 0; i < l.length && !ev._nsStop; i++) {
        x = l[i];
        if (x.once) {
          this.removeEventListener(ev.type, x.fn);
        }
        try {
          if (typeof x.fn === 'function') {
            x.fn.call(this, ev);
          } else if (typeof x.fn.handleEvent === 'function') {
            x.fn.handleEvent(ev);
          }
        } catch (e2) {
          report(e2);
        }
      }
    }
    return !ev.defaultPrevented;
  });

  function fire(target, type) {
    target.dispatchEvent({
      type: type, target: target, currentTarget: target,
      srcElement: target, bubbles: false, cancelable: false,
      composed: false, defaultPrevented: false, isTrusted: true,
      eventPhase: 2, timeStamp: Date.now(),
      preventDefault: function () { },
      stopPropagation: function () { },
      stopImmediatePropagation: function () { this._nsStop = true; }
    });
  }

  function fireLater(target, type) {
    later(function () { fire(target, type); });
  }

  function fireElement(el, type) {
    try { el.dispatchEvent(new global.Event(type)); } catch (e) { /* - */ }
  }

  /* A TimeRanges with any number of ranges. The native one holds one at
   * most (TimeRanges.bnd), so this shadows its members with own ones --
   * set while the object is still bare, before a [[Set]] could meet the
   * prototype's setter-less getters. */
  function ranges(flat) {
    var n = flat && flat.length ? flat.length >> 1 : 0;
    var proto = global.TimeRanges && global.TimeRanges.prototype;
    var tr = proto ? Object.create(proto) : {};

    function at(i, k) {
      i = Number(i);
      if (!(i >= 0 && i < n)) {
        throw domError('IndexSizeError',
                       'The index provided (' + i + ') is not in range.');
      }
      return flat[2 * Math.floor(i) + k];
    }

    Object.defineProperty(tr, 'length', { value: n });
    Object.defineProperty(tr, 'start', {
      value: function (i) { return at(i, 0); }
    });
    Object.defineProperty(tr, 'end', {
      value: function (i) { return at(i, 1); }
    });
    return tr;
  }

  function emptyTracks() {
    return { length: 0, onaddtrack: null, onremovetrack: null,
             onchange: null, getTrackById: function () { return null; } };
  }

  /* ---- SourceBufferList ---- */

  function SourceBufferList() {
    def(this, '_items', []);
    this.onaddsourcebuffer = null;
    this.onremovesourcebuffer = null;
  }
  SourceBufferList.prototype = Object.create(Target.prototype);
  SBL = SourceBufferList.prototype;
  def(SBL, 'constructor', SourceBufferList);
  prop(SBL, 'length', function () { return this._items.length; });

  def(SBL, '_set', function (items) {
    var old = this._items.length;
    var i;

    this._items = items;
    for (i = 0; i < Math.max(old, items.length); i++) {
      if (i < items.length) {
        this[i] = items[i];
      } else {
        delete this[i];
      }
    }
  });

  def(SBL, '_add', function (sb) {
    this._set(this._items.concat([sb]));
    fireLater(this, 'addsourcebuffer');
  });

  def(SBL, '_remove', function (sb) {
    var i = this._items.indexOf(sb);

    if (i >= 0) {
      this._set(this._items.slice(0, i).concat(this._items.slice(i + 1)));
      fireLater(this, 'removesourcebuffer');
    }
  });

  if (typeof global.Symbol === 'function' && global.Symbol.iterator) {
    def(SBL, global.Symbol.iterator, function () {
      return this._items.slice()[global.Symbol.iterator]();
    });
  }

  /* ---- SourceBuffer ---- */

  function SourceBuffer(ms, idx, type) {
    def(this, '_ms', ms);
    def(this, '_idx', idx);
    def(this, '_type', type);
    def(this, '_updating', false);
    def(this, '_removed', false);
    def(this, '_op', 0);
    def(this, '_tso', 0);
    def(this, '_aws', 0);
    def(this, '_awe', Infinity);
    def(this, '_mode', 'segments');
    this.onupdatestart = null;
    this.onupdate = null;
    this.onupdateend = null;
    this.onerror = null;
    this.onabort = null;
    this.audioTracks = emptyTracks();
    this.videoTracks = emptyTracks();
    this.textTracks = emptyTracks();
  }
  SourceBuffer.prototype = Object.create(Target.prototype);
  SB = SourceBuffer.prototype;
  def(SB, 'constructor', SourceBuffer);

  function usable(sb) {
    if (sb._removed || sb._ms._state === 'closed') {
      throw domError('InvalidStateError',
                     'This SourceBuffer has been removed from the ' +
                     'parent media source.');
    }
    if (sb._updating) {
      throw domError('InvalidStateError',
                     'This SourceBuffer is still processing an ' +
                     'appendBuffer or remove operation.');
    }
  }

  /* An append or remove on an ended MediaSource opens it again. */
  function reopen(ms) {
    if (ms._state === 'ended') {
      ms._state = 'open';
      mse('eos', ms._id, false);
      fireLater(ms, 'sourceopen');
    }
  }

  function toBytes(d) {
    var tag = Object.prototype.toString.call(d);

    if (d instanceof ArrayBuffer || tag === '[object ArrayBuffer]') {
      return new Uint8Array(d);
    }
    if (d && typeof ArrayBuffer.isView === 'function' &&
        ArrayBuffer.isView(d)) {
      return new Uint8Array(d.buffer, d.byteOffset, d.byteLength);
    }
    return null;
  }

  /* updatestart in one task, update and updateend in the next: a player
   * that looks at `updating` from updatestart has to see true. */
  function finish(sb, op, work, failed) {
    later(function () {
      if (sb._op !== op) {
        return;
      }
      fire(sb, 'updatestart');
      if (work) {
        work();
      }
      later(function () {
        if (sb._op !== op) {
          return;
        }
        sb._updating = false;
        if (failed) {
          fire(sb, 'error');
          fire(sb, 'updateend');
          if (sb._ms._state === 'open') {
            endOfStream(sb._ms, 'decode');
          }
        } else {
          fire(sb, 'update');
          fire(sb, 'updateend');
        }
      });
    });
  }

  prop(SB, 'updating', function () { return this._updating; });

  prop(SB, 'mode', function () { return this._mode; }, function (v) {
    v = String(v);
    if (v !== 'segments' && v !== 'sequence') {
      throw new TypeError("The mode must be 'segments' or 'sequence'.");
    }
    usable(this);
    reopen(this._ms);
    this._mode = v;
  });

  prop(SB, 'timestampOffset', function () { return this._tso; },
    function (v) {
      usable(this);
      reopen(this._ms);
      this._tso = Number(v) || 0;
    });

  prop(SB, 'appendWindowStart', function () { return this._aws; },
    function (v) {
      usable(this);
      v = Number(v);
      if (!(v >= 0) || v >= this._awe) {
        throw new TypeError('appendWindowStart out of range');
      }
      this._aws = v;
    });

  prop(SB, 'appendWindowEnd', function () { return this._awe; },
    function (v) {
      usable(this);
      v = Number(v);
      if (!(v > this._aws)) {
        throw new TypeError('appendWindowEnd out of range');
      }
      this._awe = v;
    });

  prop(SB, 'buffered', function () {
    if (this._removed) {
      throw domError('InvalidStateError',
                     'This SourceBuffer has been removed.');
    }
    return ranges(mse('buffered', this._ms._id, this._idx));
  });

  def(SB, 'appendBuffer', function (data) {
    var ms = this._ms;
    var bytes, r, op, now = 0;

    usable(this);
    bytes = toBytes(data);
    if (!bytes) {
      throw new TypeError("Failed to execute 'appendBuffer': the " +
                          "argument is not an ArrayBuffer or a view.");
    }
    reopen(ms);
    if (ms._el) {
      try { now = Number(ms._el.currentTime) || 0; } catch (e) { /* - */ }
    }
    r = mse('append', ms._id, this._idx, bytes, this._tso, this._aws,
            this._awe, this._mode === 'sequence', now);
    if (!r) {
      throw domError('InvalidStateError', 'The MediaSource is gone.');
    }
    if (r[0] === 2) {
      throw domError('QuotaExceededError',
                     'The SourceBuffer is full, and cannot free space ' +
                     'to append additional buffers.');
    }
    this._tso = r[1];
    this._updating = true;
    op = ++this._op;
    if (r[0] === 1) {
      log('append error sb=' + this._idx + ' ' + bytes.length + 'B');
    }
    finish(this, op, null, r[0] === 1);
  });

  def(SB, 'appendBufferAsync', function (data) {
    var self = this;

    return new Promise(function (resolve, reject) {
      function done() {
        self.removeEventListener('updateend', done);
        resolve();
      }
      try {
        self.addEventListener('updateend', done);
        self.appendBuffer(data);
      } catch (e) {
        self.removeEventListener('updateend', done);
        reject(e);
      }
    });
  });

  def(SB, 'abort', function () {
    var self = this;

    if (this._removed || this._ms._state !== 'open') {
      throw domError('InvalidStateError',
                     'The parent media source is not open.');
    }
    if (this._updating) {
      this._updating = false;
      this._op++;
      later(function () {
        fire(self, 'abort');
        fire(self, 'updateend');
      });
    }
    mse('abort', this._ms._id, this._idx);
    this._aws = 0;
    this._awe = Infinity;
  });

  def(SB, 'remove', function (start, end) {
    var self = this;
    var ms = this._ms;

    usable(this);
    start = Number(start);
    end = Number(end);
    if (isNaN(ms._duration) || !(start >= 0) || start > ms._duration ||
        !(end > start)) {
      throw new TypeError('The remove range is not valid.');
    }
    reopen(ms);
    this._updating = true;
    finish(this, ++this._op, function () {
      mse('remove', ms._id, self._idx, start, end);
    }, false);
  });

  def(SB, 'changeType', function (type) {
    usable(this);
    if (!MediaSource.isTypeSupported(type)) {
      throw domError('NotSupportedError',
                     'The type provided (' + type + ') is unsupported.');
    }
    reopen(this._ms);
    this._type = String(type);
  });

  /* ---- MediaSource ---- */

  function MediaSource() {
    var id = mse('new');

    if (!(id > 0)) {
      throw domError('NotSupportedError',
                     'Media Source Extensions are not available.');
    }
    def(this, '_id', id);
    def(this, '_state', 'closed');
    def(this, '_duration', NaN);
    def(this, '_el', null);
    def(this, '_url', '');
    this.sourceBuffers = new SourceBufferList();
    this.activeSourceBuffers = new SourceBufferList();
    this.onsourceopen = null;
    this.onsourceended = null;
    this.onsourceclose = null;
  }
  MediaSource.prototype = Object.create(Target.prototype);
  MS = MediaSource.prototype;
  def(MS, 'constructor', MediaSource);

  MediaSource.isTypeSupported = function (type) {
    return mse('type', String(type)) === true;
  };
  MediaSource.canConstructInDedicatedWorker = false;

  function updating(ms) {
    var i;

    for (i = 0; i < ms.sourceBuffers._items.length; i++) {
      if (ms.sourceBuffers._items[i]._updating) {
        return true;
      }
    }
    return false;
  }

  function highestEnd(ms) {
    var hi = 0;

    ms.sourceBuffers._items.forEach(function (sb) {
      var r = mse('buffered', ms._id, sb._idx);

      if (r && r.length && r[r.length - 1] > hi) {
        hi = r[r.length - 1];
      }
    });
    return hi;
  }

  function setDuration(ms, v) {
    var el = ms._el;

    if (ms._duration === v) {
      return;
    }
    ms._duration = v;
    mse('duration', ms._id, v);
    if (el) {
      later(function () {
        if (ms._el === el) {
          fireElement(el, 'durationchange');
        }
      });
    }
  }

  function endOfStream(ms, err) {
    var hi;

    ms._state = 'ended';
    mse('eos', ms._id, true);
    log('endOfStream id=' + ms._id + (err ? ' ' + err : ''));
    fireLater(ms, 'sourceended');
    if (err === undefined) {
      hi = highestEnd(ms);
      if (hi > 0) {
        setDuration(ms, hi);
      }
    }
  }

  prop(MS, 'readyState', function () { return this._state; });

  prop(MS, 'duration', function () { return this._duration; },
    function (v) {
      v = Number(v);
      if (!(v >= 0)) {
        throw new TypeError("The duration can't be negative or NaN.");
      }
      if (this._state !== 'open') {
        throw domError('InvalidStateError',
                       "The MediaSource's readyState is not 'open'.");
      }
      if (updating(this)) {
        throw domError('InvalidStateError',
                       'A SourceBuffer is still updating.');
      }
      if (v < highestEnd(this) - 0.001) {
        throw domError('InvalidStateError',
                       'The duration is less than the highest ' +
                       'buffered presentation time.');
      }
      setDuration(this, v);
    });

  def(MS, 'addSourceBuffer', function (type) {
    var idx, sb;

    type = String(type);
    if (type === '' || type === 'undefined') {
      throw new TypeError('The type provided is empty.');
    }
    if (!MediaSource.isTypeSupported(type)) {
      log('addSourceBuffer refused ' + type);
      throw domError('NotSupportedError',
                     'The type provided (' + type + ') is unsupported.');
    }
    if (this._state !== 'open') {
      throw domError('InvalidStateError',
                     "The MediaSource's readyState is not 'open'.");
    }
    idx = mse('addSource', this._id);
    if (!(idx >= 0)) {
      throw domError('QuotaExceededError',
                     'This MediaSource has reached the limit of ' +
                     'SourceBuffer objects it can handle.');
    }
    sb = new SourceBuffer(this, idx, type);
    this.sourceBuffers._add(sb);
    this.activeSourceBuffers._add(sb);
    log('addSourceBuffer id=' + this._id + ' sb=' + idx + ' ' + type);
    return sb;
  });

  def(MS, 'removeSourceBuffer', function (sb) {
    if (!sb || this.sourceBuffers._items.indexOf(sb) < 0) {
      throw domError('NotFoundError',
                     'The SourceBuffer provided is not a child of ' +
                     'this MediaSource.');
    }
    if (sb._updating) {
      sb._updating = false;
      sb._op++;
      later(function () {
        fire(sb, 'abort');
        fire(sb, 'updateend');
      });
    }
    mse('removeSource', this._id, sb._idx);
    sb._removed = true;
    this.activeSourceBuffers._remove(sb);
    this.sourceBuffers._remove(sb);
  });

  def(MS, 'endOfStream', function (err) {
    if (this._state !== 'open') {
      throw domError('InvalidStateError',
                     "The MediaSource's readyState is not 'open'.");
    }
    if (updating(this)) {
      throw domError('InvalidStateError',
                     'A SourceBuffer is still updating.');
    }
    if (err !== undefined && err !== 'network' && err !== 'decode') {
      throw new TypeError('The error provided is not valid.');
    }
    endOfStream(this, err);
  });

  def(MS, 'setLiveSeekableRange', function () { });
  def(MS, 'clearLiveSeekableRange', function () { });

  /* ---- attaching to an element ---- */

  function attach(el, ms) {
    if (ms._state !== 'closed' || ms._el) {
      log('attach refused id=' + ms._id + ' state=' + ms._state);
      return false;
    }
    if (el._nsMse && el._nsMse !== ms) {
      detach(el);
    }
    ms._el = el;
    try {
      Object.defineProperty(el, '_nsMse', {
        value: ms, writable: true, configurable: true, enumerable: false
      });
    } catch (e) {
      el._nsMse = ms;
    }
    later(function () {
      if (ms._el !== el) {
        return;
      }
      ms._state = 'open';
      log('sourceopen id=' + ms._id);
      fireElement(el, 'loadstart');
      fire(ms, 'sourceopen');
    });
    return true;
  }

  function detach(el) {
    var ms = el._nsMse;
    var items;

    if (!ms) {
      return;
    }
    el._nsMse = null;
    if (ms._el !== el) {
      return;
    }
    ms._el = null;
    items = ms.sourceBuffers._items.slice();
    items.forEach(function (sb) {
      sb._removed = true;
      sb._updating = false;
      sb._op++;
      mse('removeSource', ms._id, sb._idx);
    });
    ms.activeSourceBuffers._set([]);
    ms.sourceBuffers._set([]);
    ms._state = 'closed';
    ms._duration = NaN;
    mse('eos', ms._id, false);
    log('sourceclose id=' + ms._id);
    fireLater(ms, 'sourceclose');
  }

  function hook(name, wrapGet, wrapSet) {
    var d = Object.getOwnPropertyDescriptor(MP, name);

    if (!d || typeof d.get !== 'function') {
      return;
    }
    Object.defineProperty(MP, name, {
      configurable: true,
      enumerable: d.enumerable,
      get: wrapGet ? function () { return wrapGet.call(this, d.get); } :
        d.get,
      set: (wrapSet && d.set) ?
        function (v) { wrapSet.call(this, v, d.set); } : d.set
    });
  }

  function srcChanging(el, value) {
    var cur = el._nsMse;
    var ms = Object.prototype.hasOwnProperty.call(registry, value) ?
      registry[value] :
      /* Revoked, but this element is already playing it: a player
       * revokes the object URL as soon as the element has taken it (the
       * spec says an attachment survives that), and then hands the same
       * string to the src property. Without this the registry miss reads
       * as "some other source" and tears down the MediaSource we just
       * attached -- sourceopen never fires, no SourceBuffer is ever
       * added, and the video stays black on a page that did everything
       * right. YouTube 2026-09-16: setAttribute('src', url),
       * revokeObjectURL(url), then el.src = url. */
      ((cur && cur._url === value) ? cur : null);

    if (cur && cur !== ms) {
      detach(el);
    }
    if (ms && el._nsMse !== ms) {
      attach(el, ms);
    }
  }

  hook('src', null, function (v, set) {
    srcChanging(this, String(v));
    set.call(this, v);
  });

  hook('srcObject', null, function (v, set) {
    if (v instanceof MediaSource) {
      set.call(this, v);
      this.src = v._url || global.URL.createObjectURL(v);
      return;
    }
    if (this._nsMse) {
      detach(this);
    }
    set.call(this, v);
  });

  /* What the element reports while a MediaSource is attached comes from
   * the MediaSource: several ranges, and the duration the page set. */
  hook('buffered', function (get) {
    var ms = this._nsMse;

    if (ms && ms._state !== 'closed') {
      return ranges(mse('buffered', ms._id, -1));
    }
    return get.call(this);
  });

  hook('seekable', function (get) {
    var ms = this._nsMse;
    var r;

    if (ms && ms._state !== 'closed') {
      if (ms._duration === Infinity) {
        r = mse('buffered', ms._id, -1);
        return ranges(r && r.length ? [r[0], r[r.length - 1]] : []);
      }
      return ranges(ms._duration > 0 ? [0, ms._duration] : []);
    }
    return get.call(this);
  });

  hook('duration', function (get) {
    var ms = this._nsMse;

    if (ms && ms._state !== 'closed') {
      return ms._duration;
    }
    return get.call(this);
  });

  /* YouTube tears a player down with removeAttribute('src') and load();
   * setAttribute('src', url) is the other way in. */
  def(MP, 'removeAttribute', function (name) {
    if (this._nsMse && String(name).toLowerCase() === 'src') {
      detach(this);
    }
    return global.HTMLElement.prototype.removeAttribute.apply(this,
                                                              arguments);
  });

  def(MP, 'setAttribute', function (name, value) {
    if (String(name).toLowerCase() === 'src') {
      srcChanging(this, String(value));
    }
    return global.HTMLElement.prototype.setAttribute.apply(this,
                                                           arguments);
  });

  if (typeof MP.load === 'function') {
    (function (load) {
      def(MP, 'load', function () {
        var ms = this._nsMse;

        if (ms && this.getAttribute('src') !== ms._url) {
          detach(this);
        }
        return load.apply(this, arguments);
      });
    }(MP.load));
  }

  /* Players read dropped frames to pick a quality; none are reported
   * dropped, and the quality is held down by isTypeSupported(). */
  VP = global.HTMLVideoElement && global.HTMLVideoElement.prototype;
  if (VP && typeof VP.getVideoPlaybackQuality !== 'function') {
    def(VP, 'getVideoPlaybackQuality', function () {
      var now = 0;

      try { now = global.performance.now(); } catch (e) { /* - */ }
      return { creationTime: now, totalVideoFrames: 0,
               droppedVideoFrames: 0, corruptedVideoFrames: 0 };
    });
  }

  /* ---- object URLs ---- */

  function uuid() {
    var s = '';
    var i;

    for (i = 0; i < 32; i++) {
      s += Math.floor(Math.random() * 16).toString(16);
      if (i === 7 || i === 11 || i === 15 || i === 19) {
        s += '-';
      }
    }
    return s;
  }

  function origin() {
    var o = '';

    try { o = String(location.origin || ''); } catch (e) { /* - */ }
    if (!o || o === 'undefined') {
      try {
        o = location.protocol + '//' + location.host;
      } catch (e2) {
        o = 'null';
      }
    }
    return o;
  }

  (function (create, revoke) {
    /* The Blob section above always leaves a createObjectURL behind on
     * the device. Where there is none (the host test harness), putting
     * one in would change what everything else there sees. */
    if (typeof create !== 'function') {
      return;
    }

    function install(name, fn) {
      try { global.URL[name] = fn; } catch (e) { /* - */ }
      if (global.URL[name] !== fn) {
        try {
          Object.defineProperty(global.URL, name, {
            value: fn, writable: true, configurable: true
          });
        } catch (e2) { /* - */ }
      }
    }

    install('createObjectURL', function (obj) {
      var url;

      if (obj instanceof MediaSource) {
        url = 'blob:' + origin() + '/' + uuid();
        if (mse('bind', obj._id, url) !== true) {
          log('bind failed id=' + obj._id);
        }
        registry[url] = obj;
        obj._url = url;
        return url;
      }
      return create.apply(this, arguments);
    });

    /* Revoking the URL after the element has taken it is what players
     * do in sourceopen; the attachment stays. */
    install('revokeObjectURL', function (url) {
      url = String(url);
      if (Object.prototype.hasOwnProperty.call(registry, url)) {
        delete registry[url];
        return;
      }
      if (typeof revoke === 'function') {
        return revoke.apply(this, arguments);
      }
    });
  }(global.URL.createObjectURL, global.URL.revokeObjectURL));

  def(global.URL, '_nsMseRegistry', registry);

  global.MediaSource = undefined;
  def(global, 'MediaSource', MediaSource);
  def(global, 'SourceBuffer', SourceBuffer);
  def(global, 'SourceBufferList', SourceBufferList);
  nsTagAs(MediaSource, 'MediaSource');
  nsTagAs(SourceBuffer, 'SourceBuffer');
  nsTagAs(SourceBufferList, 'SourceBufferList');
})
