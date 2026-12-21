/* ---- viewBox --------------------------------------------------------- *
 * The one piece of SVG geometry that scripts WRITE. There is no
 * SVGSVGElement binding, so `svg.viewBox` was undefined and
 *
 *     let viewBox = clone.viewBox.baseVal;
 *     viewBox.x = viewBox.y = -6;
 *
 * -- browserscore.dev widening the box of the score dial it turns into a
 * favicon -- threw "cannot read property 'baseVal' of undefined" and took
 * the favicon update with it.
 *
 * The attribute IS the state, so the rect reads and writes it rather than
 * caching numbers: a mutation has to show up in getAttribute(), in
 * outerHTML (which is exactly what that page serialises afterwards), and
 * in the rendered SVG. baseVal and animVal are the same object -- nothing
 * here animates, and the spec has them agree when nothing does. */
(function (global, nsk) {
  "use strict";

  var proto = global.Element && global.Element.prototype;
  var SVG_NS = 'http://www.w3.org/2000/svg';
  /* Every SVG element that takes a viewBox. */
  var HOSTS = { svg: 1, symbol: 1, marker: 1, pattern: 1, view: 1 };
  var FIELDS = ['x', 'y', 'width', 'height'];

  if (!proto || Object.prototype.hasOwnProperty.call(proto, 'viewBox')) {
    return;
  }

  function hasViewBox(el) {
    return el !== null && typeof el === 'object' && el.nodeType === 1 &&
           el.namespaceURI === SVG_NS &&
           HOSTS[String(el.localName || el.tagName || '')] === 1;
  }

  /* An absent or malformed viewBox reads as all zeroes, which is what a
   * browser reports for one too. */
  function parse(el) {
    var out = [0, 0, 0, 0];
    var raw = '';
    var parts, i, n;

    try { raw = el.getAttribute('viewBox'); } catch (e) { raw = ''; }
    parts = String(raw === null || raw === undefined ? '' : raw)
            .replace(/^[\s,]+|[\s,]+$/g, '').split(/[\s,]+/);

    if (parts.length !== 4) {
      return out;
    }
    for (i = 0; i < 4; i++) {
      n = parseFloat(parts[i]);
      out[i] = isNaN(n) ? 0 : n;
    }
    return out;
  }

  function rect(el) {
    var r = {};

    FIELDS.forEach(function (name, i) {
      Object.defineProperty(r, name, {
        get: function () { return parse(el)[i]; },
        set: function (v) {
          var nums = parse(el);
          var n = Number(v);

          nums[i] = isNaN(n) ? 0 : n;
          try {
            el.setAttribute('viewBox', nums.join(' '));
          } catch (e) { }
        },
        enumerable: true,
        configurable: true
      });
    });

    return r;
  }

  Object.defineProperty(proto, 'viewBox', {
    get: function () {
      var r;

      if (!hasViewBox(this)) {
        return undefined;
      }
      r = rect(this);
      return { baseVal: r, animVal: r };
    },
    enumerable: false,
    configurable: true
  });
})
