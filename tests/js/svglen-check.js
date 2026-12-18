/* Assertions for SVGGeometryElement.getTotalLength / getPointAtLength.
 *
 * apple.com's inline-video cards size their progress ring with
 * `Math.ceil(circle.getTotalLength())`; the method was missing and the card
 * initialiser threw 24 times on one page load (2026-09-09). These check the
 * measurements against the closed forms, and that the methods stay undefined
 * on everything that is not a shape -- `el.getTotalLength ? a : b` is a live
 * feature test in the wild.
 */
(function () {
	var fails = 0;

	print('SVG getTotalLength / getPointAtLength:');

	function report(name, ok, got) {
		if (ok) {
			print('  ok   ' + name);
		} else {
			print('  FAIL ' + name + ': got ' + got);
			fails++;
		}
	}

	function near(name, got, want, tol) {
		report(name, typeof got === 'number' && isFinite(got) &&
		       Math.abs(got - want) <= (tol === undefined ? 0.01 : tol),
		       got + ' want ' + want);
	}

	function el(name, attrs) {
		var e = Object.create(SVGPROTO);
		var a = attrs || {};

		e.nodeType = 1;
		e.namespaceURI = 'http://www.w3.org/2000/svg';
		e.localName = name;
		e.tagName = name;
		e.style = {};
		e.getAttribute = function (n) {
			return Object.prototype.hasOwnProperty.call(a, n) ?
			       String(a[n]) : null;
		};
		return e;
	}

	function len(name, attrs) {
		return el(name, attrs).getTotalLength();
	}

	function path(d) {
		return len('path', { d: d });
	}

	var TAU = 2 * Math.PI;

	/* --- the shapes, against their closed forms ---------------------- */
	near('circle r=16 is 2*pi*r', len('circle', { cx: 20, cy: 20, r: 16 }),
	     TAU * 16);
	near('circle r=0 is 0', len('circle', { cx: 20, cy: 20, r: 0 }), 0);
	near('rect 30x40', len('rect', { x: 10, y: 20, width: 30, height: 40 }),
	     140);
	near('rounded rect 100x50 rx=10',
	     len('rect', { width: 100, height: 50, rx: 10 }),
	     2 * (80 + 30) + TAU * 10);
	near('rect ry alone stands in for rx',
	     len('rect', { width: 100, height: 50, ry: 10 }),
	     2 * (80 + 30) + TAU * 10);
	near('rect radius clamped to half the side',
	     len('rect', { width: 40, height: 40, rx: 999 }), TAU * 20);
	near('line 3-4-5', len('line', { x1: 0, y1: 0, x2: 3, y2: 4 }), 5);
	near('polyline', len('polyline', { points: '0,0 3,4 3,0' }), 9);
	near('polygon closes back', len('polygon', { points: '0,0 3,4 3,0' }),
	     12);
	near('ellipse 30x20 (Ramanujan)',
	     len('ellipse', { rx: 30, ry: 20 }),
	     Math.PI * (3 * 50 - Math.sqrt((3 * 30 + 20) * (30 + 3 * 20))),
	     0.5);

	/* --- paths ------------------------------------------------------- */
	near('path lines + close', path('M0 0 L3 4 L3 0 Z'), 12);
	near('path relative lines', path('m0 0 l3 4 l0 -4 z'), 12);
	near('path implicit lineto pairs', path('M0 0 10 0 10 10'), 20);
	near('path H and V', path('M0 0 H10 V10 H0 Z'), 40);
	near('path cubic along a straight line',
	     path('M0 0 C 10 0 20 0 30 0'), 30, 0.001);
	near('path quadratic along a straight line',
	     path('M0 0 Q 5 0 10 0'), 10, 0.001);
	near('path arc pair is a circle',
	     path('M 300 100 A 20 20 0 1 1 340 100 A 20 20 0 1 1 300 100 Z'),
	     TAU * 20);
	near('path arc with a zero radius is a line',
	     path('M0 0 A 0 0 0 0 1 10 0'), 10);
	near('subpaths do not join across the M',
	     path('M0 0 L10 0 M100 0 L110 0'), 20);
	near('degenerate d is 0', path(''), 0);
	near('garbage d is 0', path('M nonsense'), 0);

	/* S and T take the reflected control point from the command before
	 * them; the same curve written out in full must measure the same. */
	near('S reflects the previous cubic control point',
	     path('M0 0 C 0 10 10 10 10 0 S 20 -10 20 0'),
	     path('M0 0 C 0 10 10 10 10 0 C 10 -10 20 -10 20 0'), 0.001);
	near('S after a non-curve uses the current point',
	     path('M0 0 L5 0 S 10 5 15 0'),
	     path('M0 0 L5 0 C 5 0 10 5 15 0'), 0.001);
	near('T reflects the previous quadratic control point',
	     path('M0 0 Q 5 10 10 0 T 20 0'),
	     path('M0 0 Q 5 10 10 0 Q 15 -10 20 0'), 0.001);

	/* --- getPointAtLength -------------------------------------------- */
	function at(e, u) {
		var p = e.getPointAtLength(u);
		return [Math.round(p.x * 1000) / 1000, Math.round(p.y * 1000) / 1000];
	}

	function pt(name, got, x, y, tol) {
		tol = tol === undefined ? 0.01 : tol;
		report(name, Math.abs(got[0] - x) <= tol &&
		       Math.abs(got[1] - y) <= tol,
		       got.join(',') + ' want ' + x + ',' + y);
	}

	var line = el('line', { x1: 0, y1: 0, x2: 3, y2: 4 });
	pt('line at 0', at(line, 0), 0, 0);
	pt('line at half', at(line, 2.5), 1.5, 2);
	pt('line past the end clamps', at(line, 1000), 3, 4);
	pt('line before the start clamps', at(line, -5), 0, 0);

	var circle = el('circle', { cx: 20, cy: 20, r: 10 });
	pt('circle at 0 is 3 oclock', at(circle, 0), 30, 20);
	pt('circle at a quarter', at(circle, TAU * 10 / 4), 20, 30);
	pt('circle at half', at(circle, TAU * 10 / 2), 10, 20);

	var poly = el('polyline', { points: '0,0 10,0 10,10' });
	pt('polyline into the second segment', at(poly, 15), 10, 5);

	/* --- who carries the methods ------------------------------------- */
	function typeOn(name, tag) {
		return typeof el(tag, {})[name];
	}

	report('g has no getTotalLength', typeOn('getTotalLength', 'g') ===
	       'undefined', typeOn('getTotalLength', 'g'));
	report('svg has no getPointAtLength', typeOn('getPointAtLength', 'svg') ===
	       'undefined', typeOn('getPointAtLength', 'svg'));
	report('text has no getTotalLength', typeOn('getTotalLength', 'text') ===
	       'undefined', typeOn('getTotalLength', 'text'));
	report('path has getTotalLength', typeOn('getTotalLength', 'path') ===
	       'function', typeOn('getTotalLength', 'path'));
	report('circle has getPointAtLength',
	       typeOn('getPointAtLength', 'circle') === 'function',
	       typeOn('getPointAtLength', 'circle'));

	/* An HTML element inherits Element.prototype but not SVGPROTO, and
	 * even reaching the accessor it must answer nothing. */
	var div = Object.create(globalThis.Element.prototype);
	div.nodeType = 1;
	div.namespaceURI = 'http://www.w3.org/1999/xhtml';
	div.localName = 'div';
	report('html element has no getTotalLength',
	       typeof div.getTotalLength === 'undefined',
	       typeof div.getTotalLength);

	/* A browser carries these on SVGGeometryElement.prototype, and a
	 * library that reaches for one there must find it callable. */
	report('SVGGeometryElement.prototype.getTotalLength is a function',
	       typeof globalThis.SVGGeometryElement === 'function' &&
	       typeof globalThis.SVGGeometryElement.prototype.getTotalLength ===
	       'function',
	       typeof globalThis.SVGGeometryElement);
	near('called off the interface prototype',
	     globalThis.SVGGeometryElement.prototype.getTotalLength.call(
	         el('circle', { r: 10 })), TAU * 10);

	/* getBBox still answers where it did: the same section installs both,
	 * and an early return in it would take the pair away silently. */
	report('getBBox still on the SVG prototype',
	       typeof el('rect', {}).getBBox === 'function',
	       typeof el('rect', {}).getBBox);

	print(fails === 0 ? 'PASS' : 'FAIL (' + fails + ')');
})();
