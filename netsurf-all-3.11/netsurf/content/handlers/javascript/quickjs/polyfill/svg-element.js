/* ---- SVGElement -------------------------------------------------- *
 * There is no SVGElement binding: SVG-namespace elements are wrapped with
 * a bare prototype of their own (NSQ_XCLASS_SVG_ELEMENT, nsq_node_class()),
 * so there is no constructor for `instanceof` to walk to. That is fine as long as
 * the name merely resolves -- but a bare `e instanceof SVGElement` is a
 * ReferenceError, not a false, and it took out Gitea's file-tree
 * sidebar: Vue decides a mount point's namespace with
 *
 *   function mn(e){ if (e instanceof SVGElement) return `svg`;
 *                   if (typeof MathMLElement === `function` && ...) }
 *
 * -- MathMLElement is typeof-guarded, SVGElement is not, because no
 * browser lacks it. mount() therefore threw, and since Gitea's file
 * tree initialiser is async the rejection was swallowed whole: no error,
 * no tree, no /tree-view request, container left on `is-loading`.
 *
 * So give the name something to resolve to, and make instanceof answer
 * from the namespace rather than the prototype chain. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, defOn = nsk.defOn;

  if (typeof global.SVGElement === 'undefined') {
    var SVGElementShim = function SVGElement() {
      throw new TypeError('Illegal constructor');
    };
    /* The prototype the C side wraps SVG-namespace elements with (see
     * Window.bnd's __nsSvgProto()): make it the shim's, so a method defined on
     * SVGElement.prototype is a method of every <svg> child and of
     * nothing else -- `'getBBox' in div` is false again, which is the
     * feature test paypal.com's card measurer keys on. */
    var nsSvgProto = (typeof global.__nsSvgProto === 'function') ?
                     global.__nsSvgProto() : null;
    if (nsSvgProto !== null && typeof nsSvgProto === 'object' &&
        nsSvgProto !== (global.Element && global.Element.prototype)) {
      try {
        SVGElementShim.prototype = nsSvgProto;
        Object.defineProperty(nsSvgProto, 'constructor', {
          value: SVGElementShim, writable: true, configurable: true
        });
      } catch (ignored) { }
    }
    if (typeof Symbol !== 'undefined' && Symbol.hasInstance) {
      defOn(SVGElementShim, Symbol.hasInstance, function (node) {
        return node !== null && typeof node === 'object' &&
          node.nodeType === 1 &&
          node.namespaceURI === 'http://www.w3.org/2000/svg';
      });
    }
    def('SVGElement', SVGElementShim);
  }

  /* The prototype the C side wraps SVG-namespace nodes with, or null.
   *
   * Sections that want a method only SVG elements can see ask here rather
   * than reading SVGElement.prototype, because the two are different
   * questions. When the prototype table has no SVGElement, __nsSvgProto()
   * answers undefined and the shim above stands on a prototype of its OWN --
   * an object no node in the document inherits from. Defining getBBox()
   * there installs it nowhere while looking installed, so those sections
   * fall back to a namespace-checking accessor on Element.prototype. */
  function nsSvgElementProto() {
    var elProto = global.Element && global.Element.prototype;
    var p = (typeof global.__nsSvgProto === 'function') ?
            global.__nsSvgProto() : null;

    if (p === null || p === undefined || typeof p !== 'object' ||
        p === elProto || p === Object.prototype) {
      return null;
    }
    return p;
  }

  /* The SVG element interfaces below SVGElement, for the same reason and
   * with the same answer. tiktok.com's webapp bundle reaches for a bare
   * `SVGSVGElement` (2026-09-06 autotest: "ReferenceError: SVGSVGElement
   * is not defined" out of webapp-desktop.js, and the page stayed white),
   * and no browser lacks any of these, so nothing guards them. Each
   * resolves to a constructor that throws, whose instanceof answers from
   * the namespace and local name -- SVGGraphicsElement takes any SVG
   * element, the rest exactly one tag -- and whose prototype chains to
   * SVGElement's so `X.prototype.isPrototypeOf`-style walks terminate
   * where they expect. */
  if (typeof global.SVGSVGElement === 'undefined' && global.SVGElement) {
    (function () {
      var tags = {
        SVGGraphicsElement: null, SVGGeometryElement: null,
        SVGSVGElement: 'svg', SVGGElement: 'g', SVGPathElement: 'path',
        SVGRectElement: 'rect', SVGCircleElement: 'circle',
        SVGEllipseElement: 'ellipse', SVGLineElement: 'line',
        SVGPolylineElement: 'polyline', SVGPolygonElement: 'polygon',
        SVGTextElement: 'text', SVGTSpanElement: 'tspan',
        SVGTextPathElement: 'textPath', SVGUseElement: 'use',
        SVGImageElement: 'image', SVGDefsElement: 'defs',
        SVGSymbolElement: 'symbol', SVGClipPathElement: 'clipPath',
        SVGMaskElement: 'mask', SVGMarkerElement: 'marker',
        SVGPatternElement: 'pattern', SVGLinearGradientElement: 'linearGradient',
        SVGRadialGradientElement: 'radialGradient', SVGStopElement: 'stop',
        SVGForeignObjectElement: 'foreignObject', SVGTitleElement: 'title',
        SVGDescElement: 'desc', SVGStyleElement: 'style',
        SVGScriptElement: 'script', SVGAnimateElement: 'animate',
        SVGAElement: 'a', SVGSwitchElement: 'switch', SVGViewElement: 'view',
        SVGFilterElement: 'filter'
      };
      var isSvg = function (node) {
        return node !== null && typeof node === 'object' &&
          node.nodeType === 1 &&
          node.namespaceURI === 'http://www.w3.org/2000/svg';
      };
      Object.keys(tags).forEach(function (name) {
        var tag = tags[name];
        var ctor = function () { throw new TypeError('Illegal constructor'); };
        try {
          Object.defineProperty(ctor, 'name', { value: name, configurable: true });
        } catch (ignored) { }
        ctor.prototype = Object.create(global.SVGElement.prototype, {
          constructor: { value: ctor, writable: true, configurable: true }
        });
        if (typeof Symbol !== 'undefined' && Symbol.hasInstance) {
          defOn(ctor, Symbol.hasInstance, function (node) {
            return isSvg(node) &&
              (tag === null || node.localName === tag);
          });
        }
        def(name, ctor);
      });
    })();
  }

  return { nsSvgElementProto: nsSvgElementProto };
})
