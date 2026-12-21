(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn, markNative = nsk.markNative,
      nsHostProto = nsk.nsHostProto;

  /* document.scrollingElement: the element whose scrollTop IS the page
   * scroll. In standards mode that is the root element -- which is what
   * documentElement.scrollTop already means here -- and script written
   * after 2016 uses this instead of the `body || documentElement` dance. */
  if (global.document && !('scrollingElement' in global.document)) {
    /* On Document.prototype, reading the document it is asked on: an own
     * property would show in Object.getOwnPropertyNames(document), which
     * is ["location"] in Firefox, and the getter must not close over one
     * realm's document when the prototype is shared across a heap. */
    var scrollGet = markNative(function () {
      return this.compatMode === 'BackCompat' ?
          this.body : this.documentElement;
    });
    var docProto = null;
    try {
      Object.defineProperty(scrollGet, 'name',
                            { value: 'get scrollingElement' });
      docProto = nsHostProto(global.document);
    } catch (e0) { }
    try {
      Object.defineProperty(docProto || global.document, 'scrollingElement', {
        get: scrollGet,
        configurable: true,
        enumerable: true
      });
    } catch (e) { }
  }

  /* Element.scroll/scrollTo/scrollBy over the scrollTop/scrollLeft the
   * bindings already have. Both the (x, y) and the ({top, left}) forms
   * are in use; `behavior` is accepted and ignored, since there is no
   * animation to smooth. */
  if (global.Element && global.Element.prototype) {
    var ep = global.Element.prototype;

    var scrollArgs = function (a, b) {
      if (a !== null && typeof a === 'object') {
        return { left: a.left, top: a.top };
      }
      return { left: a, top: b };
    };

    defOn(ep, 'scrollTo', function (a, b) {
      var o = scrollArgs(a, b);
      if (o.left !== undefined && o.left !== null) this.scrollLeft = o.left;
      if (o.top !== undefined && o.top !== null) this.scrollTop = o.top;
    });
    defOn(ep, 'scroll', ep.scrollTo);
    defOn(ep, 'scrollBy', function (a, b) {
      var o = scrollArgs(a, b);
      if (o.left !== undefined && o.left !== null) {
        this.scrollLeft = (this.scrollLeft || 0) + o.left;
      }
      if (o.top !== undefined && o.top !== null) {
        this.scrollTop = (this.scrollTop || 0) + o.top;
      }
    });
  }

  /* MouseEvent.offsetX/offsetY -- the pointer's position within the
   * target's padding box. Canvas hit-testing and drag handles compute
   * their own geometry from these; without them everything lands at the
   * top-left of the document. The client coordinates and the target's
   * client rect are both available, so this is the subtraction the spec
   * defines rather than an approximation. */
  if (global.MouseEvent && global.MouseEvent.prototype &&
      !('offsetX' in global.MouseEvent.prototype)) {
    var offset = function (axis) {
      return function () {
        var t = this.target;
        var r;

        if (!t || typeof t.getBoundingClientRect !== 'function') {
          return axis === 'x' ? this.clientX : this.clientY;
        }

        r = t.getBoundingClientRect();

        return (axis === 'x' ? this.clientX - r.left :
                               this.clientY - r.top) | 0;
      };
    };

    try {
      Object.defineProperty(global.MouseEvent.prototype, 'offsetX',
                            { get: offset('x'), configurable: true });
      Object.defineProperty(global.MouseEvent.prototype, 'offsetY',
                            { get: offset('y'), configurable: true });
    } catch (e) { }
  }
})
