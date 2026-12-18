/* Setup for the SVG getTotalLength / getPointAtLength test.
 *
 * Concatenated ahead of polyfill.js by run-jstests.sh; svglen-check.js is
 * concatenated after it and asserts. The polyfill installs these two methods
 * on the SVG prototype the C side hands it through __nsSvgProto(), so the
 * chain here is the guest's: SVGPROTO inherits from Element.prototype and
 * every fake element inherits from SVGPROTO. Getting that wrong would put
 * the methods somewhere the test elements cannot see.
 */

/* Patched at top level by polyfill.js, outside its own try/catch, because in
 * the browser the bindings always exist. */
globalThis.DOMTokenList = function () { };
globalThis.DOMSettableTokenList = function () { };
globalThis.CSS = function CSS() { };

globalThis.console = {
	warn: function () { },
	error: function () { },
	log: function () { }
};

globalThis.Element = function Element() { };

var SVGPROTO = Object.create(globalThis.Element.prototype);

globalThis.__nsSvgProto = function () { return SVGPROTO; };

globalThis.document = {
	querySelector: function () { return null; },
	createElement: function () {
		return {
			querySelector: function () { return null; },
			style: {
				setProperty: function () { },
				getPropertyValue: function () { return ''; }
			}
		};
	}
};
