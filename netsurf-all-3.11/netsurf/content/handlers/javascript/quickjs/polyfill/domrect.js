/* ---- DOMRect / DOMRectReadOnly --------------------------------------
 *
 * getBoundingClientRect() already returns an object with the eight members
 * on it, and for reading geometry that is enough. What was missing is the
 * TYPE: `rect instanceof DOMRect` was a ReferenceError, `new DOMRect(...)`
 * did not exist, and neither did DOMRect.fromRect(), which is how modern
 * positioning code (floating-ui, popper's newer builds, drag libraries)
 * builds a rect to measure against.
 *
 * The constructor keeps x/y/width/height as own data properties and takes
 * the other four off the prototype, so mutating x moves left with it. The
 * rects the C side pushes carry all eight as own properties; those shadow
 * the accessors and keep working whether or not this section ran. What
 * they gain here is the prototype -- nsk_push_dom_rect() stamps it on --
 * and with it instanceof and toJSON.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  function derived(proto) {
    /* A negative width is legal and means the rect extends leftwards, so
     * the edges are the min/max of the two x values rather than x and
     * x + width. Nothing in this port produces one, but fromRect() takes
     * whatever the page hands it. */
    Object.defineProperty(proto, 'left', {
      get: function () { return Math.min(this.x, this.x + this.width); },
      configurable: true, enumerable: true
    });
    Object.defineProperty(proto, 'right', {
      get: function () { return Math.max(this.x, this.x + this.width); },
      configurable: true, enumerable: true
    });
    Object.defineProperty(proto, 'top', {
      get: function () { return Math.min(this.y, this.y + this.height); },
      configurable: true, enumerable: true
    });
    Object.defineProperty(proto, 'bottom', {
      get: function () { return Math.max(this.y, this.y + this.height); },
      configurable: true, enumerable: true
    });
  }

  function toJSON() {
    return {
      x: this.x, y: this.y,
      width: this.width, height: this.height,
      top: this.top, right: this.right,
      bottom: this.bottom, left: this.left
    };
  }

  function DOMRectReadOnly(x, y, width, height) {
    this.x = +x || 0;
    this.y = +y || 0;
    this.width = +width || 0;
    this.height = +height || 0;
  }
  derived(DOMRectReadOnly.prototype);
  DOMRectReadOnly.prototype.toJSON = toJSON;

  function DOMRect(x, y, width, height) {
    DOMRectReadOnly.call(this, x, y, width, height);
  }
  DOMRect.prototype = Object.create(DOMRectReadOnly.prototype);
  DOMRect.prototype.constructor = DOMRect;

  function fromRect(other) {
    var o = other || {};
    return new this(o.x, o.y, o.width, o.height);
  }
  DOMRect.fromRect = fromRect;
  DOMRectReadOnly.fromRect = fromRect;

  def('DOMRectReadOnly', DOMRectReadOnly);
  def('DOMRect', DOMRect);

  /* DOMPoint travels with DOMRect in the same specs and in the same
   * feature checks; it is four numbers and costs nothing to have. */
  if (!global.DOMPoint) {
    var DOMPoint = function (x, y, z, w) {
      this.x = +x || 0;
      this.y = +y || 0;
      this.z = +z || 0;
      this.w = (w === undefined) ? 1 : (+w || 0);
    };

    DOMPoint.prototype.toJSON = function () {
      return { x: this.x, y: this.y, z: this.z, w: this.w };
    };
    DOMPoint.fromPoint = function (o) {
      o = o || {};
      return new DOMPoint(o.x, o.y, o.z, o.w);
    };
    def('DOMPoint', DOMPoint);
    def('DOMPointReadOnly', DOMPoint);
  }
})
