/* ---- OffscreenCanvas ----------------------------------------------- *
 *
 * A canvas whose pixels are not in the document.  Scripts reach for it
 * for two different reasons and only one of them is about threads:
 *
 *   - as a scratch surface on the main thread -- measuring text, scaling
 *     an image, building a sprite atlas, the fingerprinting probes.  This
 *     is by far the common case and it is exactly what a detached
 *     <canvas> already is here;
 *   - as the drawing half of a worker, obtained from
 *     canvas.transferControlToOffscreen().  Workers in this port run on
 *     the browser's own thread and in the same realm, so handing the
 *     worker a wrapper around the very same element is not a compromise:
 *     the draws land on the on-screen canvas, which is the whole point of
 *     the transfer.
 *
 * So the backing store is a <canvas> element that is never inserted, the
 * same trick createImageBitmap() above already relies on.  Everything
 * below is delegation; the only real work is convertToBlob(), which has
 * to turn this port's toBlob() reply into an actual Blob.
 *
 * Without the name, a feature test does not degrade -- it throws.
 * `ReferenceError: OffscreenCanvas is not defined` escapes whatever
 * module was probing and takes the rest of that module's init with it.
 */
(function (global, nsk) {
  "use strict";
  var URLImpl = nsk.URLImpl, def = nsk.def, markNative = nsk.markNative;

  function ocElement(oc) {
    var el = oc._nsCanvas;

    if (el == null) {
      throw new TypeError(
        'OffscreenCanvas method called on an incompatible receiver');
    }
    return el;
  }

  function ocWrap(el) {
    var oc = Object.create(OffscreenCanvasImpl.prototype);

    Object.defineProperty(oc, '_nsCanvas', { value: el,
                                             configurable: true });
    Object.defineProperty(oc, '_nsListeners', { value: {},
                                                configurable: true });
    return oc;
  }

  var OffscreenCanvasImpl = function OffscreenCanvas(width, height) {
    var el;

    if (!(this instanceof OffscreenCanvasImpl)) {
      throw new TypeError("Constructor OffscreenCanvas requires 'new'");
    }
    if (arguments.length < 2) {
      throw new TypeError("Failed to construct 'OffscreenCanvas': " +
                          '2 arguments required, but only ' +
                          arguments.length + ' present.');
    }
    if (typeof document === 'undefined' || !document.createElement) {
      throw new Error('OffscreenCanvas: no document to back it with');
    }

    el = document.createElement('canvas');
    el.width = width >>> 0;
    el.height = height >>> 0;

    Object.defineProperty(this, '_nsCanvas', { value: el,
                                               configurable: true });
    Object.defineProperty(this, '_nsListeners', { value: {},
                                                  configurable: true });
  };

  /* Writing width or height clears the bitmap, on the element and so here
   * too -- `oc.width = oc.width` is the canonical "erase this" idiom and a
   * worker render loop opens every frame with it. */
  Object.defineProperty(OffscreenCanvasImpl.prototype, 'width', {
    configurable: true,
    get: function () { return ocElement(this).width; },
    set: function (v) { ocElement(this).width = v >>> 0; }
  });

  Object.defineProperty(OffscreenCanvasImpl.prototype, 'height', {
    configurable: true,
    get: function () { return ocElement(this).height; },
    set: function (v) { ocElement(this).height = v >>> 0; }
  });

  /* Only '2d' exists here.  Answering null for 'webgl' and
   * 'bitmaprenderer' is the reply the spec asks an implementation without
   * them to give, and callers do test it. */
  OffscreenCanvasImpl.prototype.getContext = function (type, options) {
    var el = ocElement(this);
    var ctx;

    if (String(type).toLowerCase() !== '2d') {
      return null;
    }
    ctx = el.getContext('2d', options);
    if (ctx != null) {
      /* ctx.canvas is the OffscreenCanvas, not the element behind it --
       * scripts read ctx.canvas.width far more often than they keep the
       * canvas itself around. The generated getter lives on the prototype,
       * so an own property legally shadows it. */
      try {
        Object.defineProperty(ctx, 'canvas',
                              { value: this, configurable: true });
      } catch (e) { }
    }
    return ctx;
  };

  /* convertToBlob([{type, quality}]) -> Promise<Blob>.
   *
   * toBlob() here calls back with a plain object carrying the bytes (see
   * HTMLCanvasElement.bnd); a real Blob is what this call is specified to
   * hand over and what its callers pass to fetch/FileReader/object URLs. */
  OffscreenCanvasImpl.prototype.convertToBlob = function (options) {
    var el = ocElement(this);
    var type = (options && options.type) ? String(options.type) :
                 'image/png';
    var quality = (options && typeof options.quality === 'number') ?
                    options.quality : undefined;

    return new Promise(function (resolve, reject) {
      try {
        el.toBlob(function (b) {
          if (b == null) {
            reject(new Error('convertToBlob: nothing to encode'));
            return;
          }
          if (typeof global.Blob === 'function' &&
              !(b instanceof global.Blob)) {
            b = new global.Blob([b.buffer], { type: b.type });
          }
          resolve(b);
        }, type, quality);
      } catch (e) {
        reject(e);
      }
    });
  };

  /* The bitmap is handed out and what stays behind is blank -- that is what
   * "transfer" means here, and a loop that forgets it would accumulate
   * frames.  The result is a canvas, which is what createImageBitmap()
   * above already vends as an ImageBitmap and what drawImage() accepts. */
  OffscreenCanvasImpl.prototype.transferToImageBitmap = function () {
    var el = ocElement(this);
    var w = el.width;
    var h = el.height;
    var out, octx;

    if (typeof document === 'undefined' || !document.createElement) {
      throw new Error('transferToImageBitmap: no document');
    }
    out = document.createElement('canvas');
    out.width = w;
    out.height = h;
    octx = out.getContext('2d');
    if (octx != null && w > 0 && h > 0) {
      try { octx.drawImage(el, 0, 0); } catch (e) { }
    }
    out.close = function () { };

    el.width = w;	/* clears it */
    return out;
  };

  /* An OffscreenCanvas is an EventTarget: it fires contextlost and
   * contextrestored.  Nothing here ever loses a context, so these keep the
   * books and never dispatch -- but a script that registers a handler must
   * not get a TypeError for its trouble. */
  OffscreenCanvasImpl.prototype.addEventListener = function (type, fn) {
    var l = this._nsListeners;

    if (typeof fn !== 'function' || l == null) { return; }
    if (!l[type]) { l[type] = []; }
    l[type].push(fn);
  };

  OffscreenCanvasImpl.prototype.removeEventListener = function (type, fn) {
    var l = this._nsListeners;
    var a = l && l[type];
    var i;

    if (!a) { return; }
    for (i = 0; i < a.length; i++) {
      if (a[i] === fn) { a.splice(i, 1); return; }
    }
  };

  OffscreenCanvasImpl.prototype.dispatchEvent = function (ev) {
    var l = this._nsListeners;
    var a = (l && ev && l[ev.type]) ? l[ev.type].slice() : [];
    var handler = ev ? this['on' + ev.type] : null;
    var i;

    if (ev == null) { return true; }
    /* A real Event has target/currentTarget as read-only accessors, and this
     * is handed both kinds: a synthetic {type} object and, from a fixture or
     * a library, an actual Event. Filling them in is a courtesy to the
     * former, never a reason to fail the latter. */
    try {
      if (ev.target === undefined || ev.target === null) { ev.target = this; }
      ev.currentTarget = this;
    } catch (e) { }
    if (typeof handler === 'function') {
      try { handler.call(this, ev); } catch (e) { }
    }
    for (i = 0; i < a.length; i++) {
      try { a[i].call(this, ev); } catch (e) { }
    }
    return true;
  };

  OffscreenCanvasImpl.prototype.oncontextlost = null;
  OffscreenCanvasImpl.prototype.oncontextrestored = null;

  if (typeof Symbol === 'function' && Symbol.toStringTag) {
    try {
      Object.defineProperty(OffscreenCanvasImpl.prototype, Symbol.toStringTag,
                            { value: 'OffscreenCanvas', configurable: true });
    } catch (e) { }
  }

  def('OffscreenCanvas', OffscreenCanvasImpl);

  /* The context an OffscreenCanvas vends is the same C object a <canvas>
   * vends, so the two interface names name one constructor here.  Publishing
   * it matters for the `ctx instanceof OffscreenCanvasRenderingContext2D`
   * spelling of "did I get a 2d context"; the cost is that the test also
   * passes for an on-screen context, which no code depends on being false. */
  if (typeof global.CanvasRenderingContext2D === 'function' &&
      typeof global.OffscreenCanvasRenderingContext2D !== 'function') {
    /* Not def(): that publishes the interface name onto the constructor,
     * and this one already has a name of its own to keep. */
    try {
      Object.defineProperty(global, 'OffscreenCanvasRenderingContext2D', {
        value: global.CanvasRenderingContext2D,
        writable: true,
        configurable: true
      });
    } catch (e) { }
  }

  /* canvas.transferControlToOffscreen(): the other way to get one, and the
   * only way a worker gets one.  Same element behind the wrapper, so the
   * worker's draws show up on the page.  The spec forbids a second transfer
   * and forbids touching the element's own context afterwards; the first is
   * cheap to enforce and scripts do rely on the throw. */
  if (typeof global.HTMLCanvasElement === 'function' &&
      global.HTMLCanvasElement.prototype != null &&
      typeof global.HTMLCanvasElement.prototype.transferControlToOffscreen !==
        'function') {
    try {
      global.HTMLCanvasElement.prototype.transferControlToOffscreen =
        markNative(function transferControlToOffscreen() {
          var oc;

          if (this._nsOffscreen != null) {
            throw new (global.DOMException || Error)(
              'Cannot transfer control from a canvas for more than one time.',
              'InvalidStateError');
          }
          oc = ocWrap(this);
          /* A DOM element here is an ordinary engine object, so this is
           * only belt and braces -- but a transfer that threw because the
           * bookkeeping would not stick would be a poor trade. */
          try {
            Object.defineProperty(this, '_nsOffscreen',
                                  { value: oc, configurable: true });
          } catch (e2) {
            this._nsOffscreen = oc;
          }
          return oc;
        });
    } catch (e) { }
  }

  def('URL', URLImpl);
  /* The prefixed alias every browser still ships. delta.com's bundle
   * reads `window.webkitURL.createObjectURL` (2026-09-06 sweep): the
   * property was undefined, the TypeError killed the whole app, and the
   * page stayed blank. Same object, so createObjectURL added below lands
   * on both names. */
  def('webkitURL', URLImpl);
})
