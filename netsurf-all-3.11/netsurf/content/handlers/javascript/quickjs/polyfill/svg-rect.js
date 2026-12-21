/* ---- createSVGRect ------------------------------------------------- *
 * Leaflet decides whether it can draw vector layers at all with
 *
 *   svg = !!(document.createElementNS && svgCreate('svg').createSVGRect)
 *
 * -- existence, never a call. With no SVGSVGElement binding the answer
 * here was undefined, Browser.svg came out false, and _createRenderer()
 * fell through svg() to null. Every layer add then walked
 * getRenderer -> hasLayer(null) -> stamp(null) -> `'_leaflet_id' in null`,
 * an unhandled rejection per layer: deepstatemap.live lost the whole
 * frontline overlay while the base tiles looked fine.
 *
 * An accessor on Element.prototype, answering only in the SVG namespace,
 * keeps `div.createSVGRect` undefined the way a browser would. The
 * function itself is the spec's: a fresh all-zero rect. */
(function (global, nsk) {
  "use strict";
  var markNative = nsk.markNative, nsSvgElementProto = nsk.nsSvgElementProto;

  var proto = global.Element && global.Element.prototype;
  if (!proto ||
      Object.prototype.hasOwnProperty.call(proto, 'createSVGRect')) {
    return;
  }
  var createSVGRect = function createSVGRect() {
    return { x: 0, y: 0, width: 0, height: 0 };
  };
  markNative(createSVGRect);
  /* On the C side's SVG prototype when there is one (see the SVGElement
   * shim): a plain method, and `'createSVGRect' in div` stays false. */
  var svgProto = nsSvgElementProto();
  if (svgProto) {
    Object.defineProperty(svgProto, 'createSVGRect', {
      value: createSVGRect, writable: true, enumerable: false,
      configurable: true
    });
    return;
  }
  Object.defineProperty(proto, 'createSVGRect', {
    get: function () {
      return (this !== null && typeof this === 'object' &&
              this.namespaceURI === 'http://www.w3.org/2000/svg')
          ? createSVGRect : undefined;
    },
    enumerable: false,
    configurable: true
  });
})
