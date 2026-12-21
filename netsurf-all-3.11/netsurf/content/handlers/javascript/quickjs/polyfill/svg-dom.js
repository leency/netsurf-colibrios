/* ---- Minimal SVG element DOM -------------------------------------- *
 * SVG elements here are generic elements with the SVG namespaceURI; the
 * SVG DOM's typed accessors (SVGAnimatedLength geometry, text metrics)
 * have no native backing. The pieces scripts feature-test are provided
 * over the attributes: x/y/width/height as SVGAnimatedLength views, and
 * SVGTextContentElement.getNumberOfChars(). */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn;

  var SVG_NS = 'http://www.w3.org/2000/svg';

  if (typeof Element !== 'function' || !Element.prototype) {
    return;
  }

  function animatedLength(el, attr) {
    var raw = el.getAttribute(attr);
    var num = raw === null ? 0 : parseFloat(raw);

    if (num !== num) {
      num = 0;
    }
    var lengthView = {
      value: num,
      valueAsString: raw === null ? '0' : String(raw),
      valueInSpecifiedUnits: num
    };
    return { baseVal: lengthView, animVal: lengthView };
  }

  ['x', 'y', 'width', 'height'].forEach(function (name) {
    var desc = Object.getOwnPropertyDescriptor(Element.prototype, name);

    if (desc !== undefined) {
      return;
    }
    try {
      Object.defineProperty(Element.prototype, name, {
        configurable: true,
        get: function () {
          if (this.namespaceURI !== SVG_NS) {
            return undefined;
          }
          return animatedLength(this, name);
        },
        /* A getter with no setter here made `el.width = 24` throw
         * "no setter for property" on EVERY element that has no width of
         * its own -- which is every custom element before it upgrades.
         * Strict-mode code does not survive that: Polymer writes
         * `node.width` while stamping a template, and on youtube's search
         * results the write reached this accessor and killed the property
         * -effects pass for all 20 <ytd-video-renderer> rows, leaving them
         * in the DOM with no content.
         *
         * Elements that really have a width (img, canvas, iframe, ...)
         * declare it on their own prototype and never reach this. So the
         * setter only has to do what the assignment would have done if
         * this accessor were not in the way: for an SVG element, write the
         * attribute the getter reads back; for anything else, an ordinary
         * own property. */
        set: function (v) {
          if (this.namespaceURI === SVG_NS) {
            this.setAttribute(name, v);
            return;
          }
          Object.defineProperty(this, name, {
            value: v,
            writable: true,
            enumerable: true,
            configurable: true
          });
        }
      });
    } catch (e) { }
  });

  if (typeof Element.prototype.getNumberOfChars !== 'function') {
    defOn(Element.prototype, 'getNumberOfChars', function () {
      return String(this.textContent || '').length;
    });
  }
})
