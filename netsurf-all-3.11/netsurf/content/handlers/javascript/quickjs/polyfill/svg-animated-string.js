/* ---- SVGAnimatedString -------------------------------------------- *
 * The same shape of failure as SVGElement, from the other direction.
 * In a browser the `href` and `className` of an SVG element are not
 * strings but SVGAnimatedString wrappers, so code that touches either
 * on an arbitrary element has to branch:
 *
 *   new URL(e.href instanceof SVGAnimatedString ? e.href.animVal
 *                                               : e.href, e.baseURI)
 *
 * -- vuejs.org's link prefetcher, run over `#app a` in a forEach.  This
 * port has no such wrapper: those attributes are plain strings, so the
 * branch it wants is the else, and the only thing standing between it
 * and that answer is the name resolving.  Unguarded, it does not: the
 * ReferenceError escaped the forEach, killed the timer callback around
 * it, and took the rest of that turn's work with it.
 *
 * Default instanceof semantics are exactly right here -- nothing in
 * this DOM is an instance, and a string is not an object, so every such
 * test answers false and the string path runs. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  if (typeof global.SVGAnimatedString === 'undefined') {
    var SVGAnimatedStringShim = function SVGAnimatedString() {
      throw new TypeError('Illegal constructor');
    };
    def('SVGAnimatedString', SVGAnimatedStringShim);
  }
})
