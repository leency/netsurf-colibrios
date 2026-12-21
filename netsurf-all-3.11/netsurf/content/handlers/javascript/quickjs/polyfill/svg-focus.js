/* ---- HTMLOrSVGElement on the SVGElement shim ------------------------
 *
 * `focus()`, `blur()` and `tabIndex` are the rest of the HTMLOrSVGElement
 * mixin; they live on Element.prototype in the bindings (Element.bnd), so
 * a real SVG node -- which gets the plain Element prototype -- finds them
 * there. What it cannot answer is the interface's own copy:
 *
 *     Object.getOwnPropertyDescriptor(SVGElement.prototype, "tabIndex")
 *
 * The `SVGElement` above is a bare shim whose prototype carries nothing,
 * so lend it the accessors (dataset is native: see nsq_svg_dataset()).
 */
(function (global, nsk) {
  "use strict";
  var describe = nsk.describe, warn = nsk.warn;

  var el = global.Element && global.Element.prototype;
  var svg = (typeof global.SVGElement === 'function') ?
            global.SVGElement.prototype : null;
  var MEMBERS = ['focus', 'blur', 'tabIndex'];
  var i, desc;

  if (!el || !svg) {
    return;
  }

  for (i = 0; i < MEMBERS.length; i++) {
    desc = Object.getOwnPropertyDescriptor(el, MEMBERS[i]);
    if (!desc ||
        Object.prototype.hasOwnProperty.call(svg, MEMBERS[i])) {
      continue;
    }
    try {
      Object.defineProperty(svg, MEMBERS[i], desc);
    } catch (e) {
      warn(MEMBERS[i] + ' on SVGElement: ' + describe(e));
    }
  }
})
