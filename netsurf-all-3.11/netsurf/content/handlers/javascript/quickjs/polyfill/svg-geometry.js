/* ---- SVG geometry: getBBox, getComputedTextLength, getSubStringLength --
 *
 * There are no SVG element bindings (see SVGElement above), so an SVG
 * <text> had none of the measuring methods a chart library lives on.
 * Highcharts sizes every axis from label.getBBox() and, finding no
 * getBBox, falls back to offsetWidth/offsetHeight -- which an SVG
 * element does not have either: undefined went into the axis arithmetic
 * and the whole plot area came out x="NaN" width="NaN"
 * translate(NaN,20). The results-history chart on speedtest.net/results
 * was an empty grey band (2026-09-02).
 *
 * Like createSVGRect these live on Element.prototype as accessors that
 * answer only in the SVG namespace, so `div.getBBox` stays undefined and
 * Highcharts' `element.getBBox ? ... : offsetWidth` takes the right arm
 * for its HTML labels too.
 *
 * Geometry comes from the attributes: rect/circle/ellipse/line/polygon
 * directly, <path> by walking its `d` (curve control points count, arcs
 * are sampled at their axis extremes), containers as the union of their
 * children with each child's own translate/scale/rotate/matrix applied.
 * Text is measured in the front end's font through __nsTextWidth()
 * (Window.bnd), the size resolved from inline style / presentation
 * attributes down the SVG chain -- Highcharts sets `font-size: 0.875rem`
 * inline -- with the ascent/descent proportions canvas measureText()
 * uses. Deliberately no getComputedStyle() below the outer <svg>: those
 * nodes have no box, and a boxless read forces a full re-box. */
(function (global, nsk) {
  "use strict";
  var markNative = nsk.markNative, nsSvgElementProto = nsk.nsSvgElementProto;

  var proto = global.Element && global.Element.prototype;
  /* The C side's own SVG prototype (SVGElement.prototype, see the shim
   * above): then the methods go there as plain methods and
   * Element.prototype is left alone. Null where there is none. */
  var svgProto = nsSvgElementProto();
  var SVG_NS = 'http://www.w3.org/2000/svg';
  var ASCENT = 0.91, DESCENT = 0.21;	/* of the font size; Arial-like */
  var CONTAINERS = { svg: 1, g: 1, a: 1, 'switch': 1, symbol: 1,
                     marker: 1, pattern: 1, mask: 1, clipPath: 1 };
  var UNRENDERED = { defs: 1, title: 1, desc: 1, metadata: 1, clipPath: 1,
                     mask: 1, marker: 1, pattern: 1, symbol: 1,
                     linearGradient: 1, radialGradient: 1, filter: 1,
                     style: 1, script: 1 };
  var rootPxCache = 0;

  if (!proto || Object.prototype.hasOwnProperty.call(proto, 'getBBox') ||
      (svgProto &&
       Object.prototype.hasOwnProperty.call(svgProto, 'getBBox'))) {
    return;
  }

  function isSvg(el) {
    return el !== null && typeof el === 'object' && el.nodeType === 1 &&
           el.namespaceURI === SVG_NS;
  }

  function nameOf(el) {
    return String(el.localName || el.tagName || '');
  }

  function attr(el, name) {
    var v = el.getAttribute ? el.getAttribute(name) : null;
    return (v === null || v === undefined) ? '' : String(v);
  }

  function num(v, dflt) {
    var n = parseFloat(v);
    return isNaN(n) ? dflt : n;
  }

  function styleOf(el, prop, attrName) {
    var v = '';
    try { v = el.style ? el.style[prop] : ''; } catch (e) { }
    if (!v) { v = attr(el, attrName); }
    return v ? String(v) : '';
  }

  function hidden(el) {
    return styleOf(el, 'display', 'display') === 'none';
  }

  /* A CSS length in px; relative sizes against the parent's. */
  function lengthPx(v, parentPx, rootPx) {
    var n = parseFloat(v);
    var s = String(v).replace(/^\s+|\s+$/g, '').toLowerCase();

    if (isNaN(n)) {
      return ({ 'xx-small': 9, 'x-small': 10, small: 13, medium: 16,
                large: 18, 'x-large': 24, 'xx-large': 32,
                smaller: parentPx / 1.2, larger: parentPx * 1.2 })[s] || 0;
    }
    if (/rem$/.test(s)) { return n * rootPx; }
    if (/em$/.test(s)) { return n * parentPx; }
    if (/%$/.test(s)) { return n * parentPx / 100; }
    if (/pt$/.test(s)) { return n * 96 / 72; }
    if (/pc$/.test(s)) { return n * 16; }
    return n;				/* px, or unitless user units */
  }

  function rootPx() {
    if (!rootPxCache) {
      try {
        rootPxCache = parseFloat(global.getComputedStyle(
          global.document.documentElement).fontSize) || 0;
      } catch (e) { }
      if (!(rootPxCache > 0)) { rootPxCache = 16; }
    }
    return rootPxCache;
  }

  function weightOf(v, cur) {
    var n;

    v = String(v).replace(/^\s+|\s+$/g, '').toLowerCase();
    if (v === 'bold') { return 700; }
    if (v === 'normal') { return 400; }
    if (v === 'bolder') { return Math.min(900, cur + 300); }
    if (v === 'lighter') { return Math.max(100, cur - 300); }
    n = parseInt(v, 10);
    return isNaN(n) ? cur : n;
  }

  /* The SVG chain of an element, outermost <svg> first. */
  function chainOf(el) {
    var chain = [];
    var e;

    for (e = el; isSvg(e); e = e.parentNode) { chain.unshift(e); }
    return chain;
  }

  function fontOf(el) {
    var chain = chainOf(el);
    var root = rootPx();
    var px = root, family = '', weight = 400, italic = false;
    var start = 0;
    var i, e, v, p, cs;

    /* The outer <svg> has a box, so its computed style carries what the
     * page's CSS gave it, inline included. Everything below is inline
     * style and presentation attributes only. */
    if (chain.length) {
      try {
        cs = global.getComputedStyle(chain[0]);
        v = parseFloat(cs.fontSize);
        if (v > 0) {
          px = v;
          start = 1;
        }
        if (cs.fontFamily) { family = String(cs.fontFamily); }
        if (cs.fontWeight) { weight = weightOf(cs.fontWeight, weight); }
        italic = cs.fontStyle === 'italic' || cs.fontStyle === 'oblique';
      } catch (e2) { }
    }
    for (i = start; i < chain.length; i++) {
      e = chain[i];
      v = styleOf(e, 'fontSize', 'font-size');
      if (v) {
        p = lengthPx(v, px, root);
        if (p > 0) { px = p; }
      }
      v = styleOf(e, 'fontFamily', 'font-family');
      if (v) { family = v; }
      v = styleOf(e, 'fontWeight', 'font-weight');
      if (v) { weight = weightOf(v, weight); }
      v = styleOf(e, 'fontStyle', 'font-style');
      if (v) { italic = (v === 'italic' || v === 'oblique'); }
    }
    family = family.split(',')[0].replace(/^\s*["']?|["']?\s*$/g, '');
    return { px: px, family: family, weight: weight, italic: italic };
  }

  function textWidth(text, font) {
    var w = 0;

    if (!text) { return 0; }
    try {
      if (typeof global.__nsTextWidth === 'function') {
        w = Number(global.__nsTextWidth(text, font.px, font.family,
                                        font.weight, font.italic));
      }
    } catch (e) { w = 0; }
    if (!(w > 0)) { w = text.length * font.px * 0.55; }
    return w;
  }

  function box(x, y, w, h) {
    return { x: x, y: y, width: w, height: h };
  }

  function union(a, b) {
    var x1, y1, x2, y2;

    if (!a) { return b; }
    if (!b) { return a; }
    x1 = Math.min(a.x, b.x);
    y1 = Math.min(a.y, b.y);
    x2 = Math.max(a.x + a.width, b.x + b.width);
    y2 = Math.max(a.y + a.height, b.y + b.height);
    return box(x1, y1, x2 - x1, y2 - y1);
  }

  function point(x, y) {
    return box(x, y, 0, 0);
  }

  /* Text: the runs, one per <tspan> that starts a new line with its own
   * x or dy (Highcharts' multi-line labels), each anchored per
   * text-anchor, the box their union. */
  function textBox(el, font) {
    var x0 = num(attr(el, 'x'), 0), y0 = num(attr(el, 'y'), 0);
    var cur = { x: x0 + num(attr(el, 'dx'), 0),
                y: y0 + num(attr(el, 'dy'), 0), text: '' };
    var lines = [];
    var kids = el.childNodes || [];
    var anchor = styleOf(el, 'textAnchor', 'text-anchor');
    var out = null;
    var i, k, ax, ady, w, left, line, h;

    for (i = 0; i < kids.length; i++) {
      k = kids[i];
      if (k.nodeType === 3) {
        cur.text += String(k.nodeValue || '');
      } else if (k.nodeType === 1) {
        ax = attr(k, 'x');
        ady = attr(k, 'dy');
        if ((ax !== '' || ady !== '') && cur.text) {
          lines.push(cur);
          cur = { x: cur.x, y: cur.y, text: '' };
        }
        if (ax !== '') { cur.x = num(ax, cur.x); }
        if (ady !== '') { cur.y += lengthPx(ady, font.px, rootPx()); }
        cur.text += String(k.textContent || '');
      }
    }
    lines.push(cur);

    h = (ASCENT + DESCENT) * font.px;
    for (i = 0; i < lines.length; i++) {
      line = lines[i];
      if (!line.text) { continue; }
      w = textWidth(line.text, font);
      left = line.x - (anchor === 'middle' ? w / 2 :
                       anchor === 'end' ? w : 0);
      out = union(out, box(left, line.y - ASCENT * font.px, w, h));
    }
    return out;
  }

  function pointsBox(s) {
    var nums = String(s).split(/[\s,]+/).filter(function (v) {
      return v !== '';
    }).map(parseFloat);
    var out = null;
    var i;

    for (i = 0; i + 1 < nums.length; i += 2) {
      if (!isNaN(nums[i]) && !isNaN(nums[i + 1])) {
        out = union(out, point(nums[i], nums[i + 1]));
      }
    }
    return out;
  }

  /* Endpoint-to-centre conversion from the SVG spec (F.6.5): the centre,
   * the radii (enlarged if the given pair cannot span the endpoints),
   * the x-axis rotation and the swept angle range. null when the arc
   * has degenerated -- a zero radius, which the spec draws as a line. */
  function arcCentre(x1, y1, rx, ry, phi, fa, fs, x2, y2) {
    var rad, cosp, sinp, dx, dy, x1p, y1p, lam, n, d, coef, cxp, cyp;
    var cx, cy, t1, t2, dt;

    rx = Math.abs(rx);
    ry = Math.abs(ry);
    if (!rx || !ry) { return null; }
    rad = phi * Math.PI / 180;
    cosp = Math.cos(rad);
    sinp = Math.sin(rad);
    dx = (x1 - x2) / 2;
    dy = (y1 - y2) / 2;
    x1p = cosp * dx + sinp * dy;
    y1p = -sinp * dx + cosp * dy;
    lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lam > 1) {
      rx *= Math.sqrt(lam);
      ry *= Math.sqrt(lam);
    }
    n = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
    d = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
    coef = (d ? Math.sqrt(Math.max(0, n / d)) : 0) * (fa === fs ? -1 : 1);
    cxp = coef * rx * y1p / ry;
    cyp = -coef * ry * x1p / rx;
    cx = cosp * cxp - sinp * cyp + (x1 + x2) / 2;
    cy = sinp * cxp + cosp * cyp + (y1 + y2) / 2;
    t1 = Math.atan2((y1p - cyp) / ry, (x1p - cxp) / rx);
    t2 = Math.atan2((-y1p - cyp) / ry, (-x1p - cxp) / rx);
    dt = t2 - t1;
    if (fs && dt < 0) { dt += 2 * Math.PI; }
    else if (!fs && dt > 0) { dt -= 2 * Math.PI; }
    return { cx: cx, cy: cy, rx: rx, ry: ry, rot: rad,
             cos: cosp, sin: sinp, t1: t1, dt: dt };
  }

  /* The point at angle t on a converted arc. */
  function arcPoint(a, t) {
    var c = Math.cos(t), s = Math.sin(t);

    return [a.cx + a.rx * c * a.cos - a.ry * s * a.sin,
            a.cy + a.rx * c * a.sin + a.ry * s * a.cos];
  }

  /* An elliptical arc's extent: the endpoints, then every multiple of 90
   * degrees inside the sweep -- exact for an unrotated ellipse, which is
   * every arc Highcharts draws (its circle markers are two half-arcs). */
  function arcBox(x1, y1, rx, ry, phi, fa, fs, x2, y2) {
    var out = union(point(x1, y1), point(x2, y2));
    var a = arcCentre(x1, y1, rx, ry, phi, fa, fs, x2, y2);
    var from, to, k, t, p, guard;

    if (a === null) { return out; }
    from = Math.min(a.t1, a.t1 + a.dt);
    to = Math.max(a.t1, a.t1 + a.dt);
    guard = 0;
    for (k = Math.ceil(from / (Math.PI / 2));
         k * Math.PI / 2 <= to && guard < 6; k++, guard++) {
      t = k * Math.PI / 2;
      p = arcPoint(a, t);
      out = union(out, point(p[0], p[1]));
    }
    return out;
  }

  /* A `d` as command letters and numbers, in order. */
  function pathTokens(d) {
    var re = /([MmLlHhVvCcSsQqTtAaZz])|(-?\.?\d+(?:\.\d+)?(?:[eE][-+]?\d+)?)/g;
    var toks = [];
    var m;

    while ((m = re.exec(d)) !== null) {
      toks.push(m[1] ? m[1] : parseFloat(m[2]));
    }
    return toks;
  }

  var PATH_ARGS = { M: 2, L: 2, H: 1, V: 1, C: 6, S: 4, Q: 4, T: 2, A: 7 };

  function pathBox(d) {
    var toks = pathTokens(d);
    var need = PATH_ARGS;
    var i = 0, cmd = '', x = 0, y = 0, sx = 0, sy = 0, out = null;
    var rel, n, a, j, ex, ey;

    while (i < toks.length) {
      if (typeof toks[i] === 'string') {
        cmd = toks[i++];
        if (cmd === 'Z' || cmd === 'z') {
          x = sx;
          y = sy;
          cmd = '';
          continue;
        }
        continue;
      }
      if (!cmd) { i++; continue; }
      rel = cmd === cmd.toLowerCase();
      n = need[cmd.toUpperCase()];
      if (i + n > toks.length) { break; }
      for (j = 0; j < n; j++) {
        if (typeof toks[i + j] !== 'number') { n = -1; break; }
      }
      if (n < 0) { cmd = ''; continue; }
      a = toks.slice(i, i + n);
      i += n;
      switch (cmd.toUpperCase()) {
      case 'M':
        x = rel ? x + a[0] : a[0];
        y = rel ? y + a[1] : a[1];
        sx = x;
        sy = y;
        out = union(out, point(x, y));
        cmd = rel ? 'l' : 'L';	/* implicit lineto pairs follow */
        break;
      case 'L':
      case 'T':
        x = rel ? x + a[0] : a[0];
        y = rel ? y + a[1] : a[1];
        out = union(out, point(x, y));
        break;
      case 'H':
        x = rel ? x + a[0] : a[0];
        out = union(out, point(x, y));
        break;
      case 'V':
        y = rel ? y + a[0] : a[0];
        out = union(out, point(x, y));
        break;
      case 'C':
        out = union(out, point(rel ? x + a[0] : a[0], rel ? y + a[1] : a[1]));
        out = union(out, point(rel ? x + a[2] : a[2], rel ? y + a[3] : a[3]));
        x = rel ? x + a[4] : a[4];
        y = rel ? y + a[5] : a[5];
        out = union(out, point(x, y));
        break;
      case 'S':
      case 'Q':
        out = union(out, point(rel ? x + a[0] : a[0], rel ? y + a[1] : a[1]));
        x = rel ? x + a[2] : a[2];
        y = rel ? y + a[3] : a[3];
        out = union(out, point(x, y));
        break;
      case 'A':
        ex = rel ? x + a[5] : a[5];
        ey = rel ? y + a[6] : a[6];
        out = union(out, arcBox(x, y, a[0], a[1], a[2], a[3] !== 0,
                                a[4] !== 0, ex, ey));
        x = ex;
        y = ey;
        break;
      }
    }
    return out;
  }

  function mul(m, n) {
    return [m[0] * n[0] + m[2] * n[1], m[1] * n[0] + m[3] * n[1],
            m[0] * n[2] + m[2] * n[3], m[1] * n[2] + m[3] * n[3],
            m[0] * n[4] + m[2] * n[5] + m[4],
            m[1] * n[4] + m[3] * n[5] + m[5]];
  }

  /* The element's own transform as a matrix, or null for none. */
  function transformOf(el) {
    var s = attr(el, 'transform') || styleOf(el, 'transform', '');
    var re = /(matrix|translate|scale|rotate|skewX|skewY)\s*\(([^)]*)\)/g;
    var m = null;
    var t, a, mm, r, c, sn;

    if (!s || s === 'none') { return null; }
    while ((t = re.exec(s)) !== null) {
      a = t[2].split(/[\s,]+/).filter(function (v) {
        return v !== '';
      }).map(parseFloat);
      mm = null;
      switch (t[1]) {
      case 'matrix':
        if (a.length === 6) { mm = a; }
        break;
      case 'translate':
        mm = [1, 0, 0, 1, a[0] || 0, a[1] || 0];
        break;
      case 'scale':
        mm = [a[0] || 0, 0, 0, (a.length > 1 ? a[1] : a[0]) || 0, 0, 0];
        break;
      case 'rotate':
        r = (a[0] || 0) * Math.PI / 180;
        c = Math.cos(r);
        sn = Math.sin(r);
        mm = [c, sn, -sn, c, 0, 0];
        if (a.length > 2) {
          mm = mul(mul([1, 0, 0, 1, a[1], a[2]], mm),
                   [1, 0, 0, 1, -a[1], -a[2]]);
        }
        break;
      case 'skewX':
        mm = [1, 0, Math.tan((a[0] || 0) * Math.PI / 180), 1, 0, 0];
        break;
      case 'skewY':
        mm = [1, Math.tan((a[0] || 0) * Math.PI / 180), 0, 1, 0, 0];
        break;
      }
      if (mm) { m = m ? mul(m, mm) : mm; }
    }
    return m;
  }

  function applyMatrix(b, m) {
    var xs = [b.x, b.x + b.width, b.x, b.x + b.width];
    var ys = [b.y, b.y, b.y + b.height, b.y + b.height];
    var out = null;
    var i;

    for (i = 0; i < 4; i++) {
      out = union(out, point(m[0] * xs[i] + m[2] * ys[i] + m[4],
                             m[1] * xs[i] + m[3] * ys[i] + m[5]));
    }
    return out;
  }

  function childrenBox(el) {
    var kids = el.childNodes || [];
    var out = null;
    var i, k, b, m;

    for (i = 0; i < kids.length; i++) {
      k = kids[i];
      if (!isSvg(k) || UNRENDERED[nameOf(k)] || hidden(k)) { continue; }
      b = boxOf(k);
      if (!b) { continue; }
      m = transformOf(k);
      if (m) { b = applyMatrix(b, m); }
      if (nameOf(k) === 'svg') {
        b = box(b.x + num(attr(k, 'x'), 0), b.y + num(attr(k, 'y'), 0),
                b.width, b.height);
      }
      out = union(out, b);
    }
    return out;
  }

  /* The bounding box in the element's own user space: children's
   * transforms apply, its own does not (that is the caller's). */
  function boxOf(el) {
    var name = nameOf(el);
    var r, rx, ry;

    switch (name) {
    case 'rect':
    case 'image':
    case 'foreignObject':
      return box(num(attr(el, 'x'), 0), num(attr(el, 'y'), 0),
                 Math.max(0, num(attr(el, 'width'), 0)),
                 Math.max(0, num(attr(el, 'height'), 0)));
    case 'circle':
      r = Math.abs(num(attr(el, 'r'), 0));
      return box(num(attr(el, 'cx'), 0) - r, num(attr(el, 'cy'), 0) - r,
                 2 * r, 2 * r);
    case 'ellipse':
      rx = Math.abs(num(attr(el, 'rx'), 0));
      ry = Math.abs(num(attr(el, 'ry'), 0));
      return box(num(attr(el, 'cx'), 0) - rx, num(attr(el, 'cy'), 0) - ry,
                 2 * rx, 2 * ry);
    case 'line':
      return union(point(num(attr(el, 'x1'), 0), num(attr(el, 'y1'), 0)),
                   point(num(attr(el, 'x2'), 0), num(attr(el, 'y2'), 0)));
    case 'polyline':
    case 'polygon':
      return pointsBox(attr(el, 'points'));
    case 'path':
      return pathBox(attr(el, 'd'));
    case 'text':
    case 'tspan':
      return textBox(el, fontOf(el));
    case 'use':
      return null;
    default:
      return CONTAINERS[name] ? childrenBox(el) : null;
    }
  }

  function finite(b) {
    var out = b || box(0, 0, 0, 0);

    if (!isFinite(out.x) || !isFinite(out.y) ||
        !isFinite(out.width) || !isFinite(out.height)) {
      return box(0, 0, 0, 0);
    }
    return out;
  }

  function getBBox() {
    if (!isSvg(this)) { return box(0, 0, 0, 0); }
    return finite(boxOf(this));
  }

  function textOf(el) {
    return String(el.textContent || '');
  }

  function getComputedTextLength() {
    if (!isSvg(this)) { return 0; }
    return textWidth(textOf(this), fontOf(this));
  }

  function getSubStringLength(start, n) {
    var s;

    if (!isSvg(this)) { return 0; }
    s = textOf(this);
    start = Math.max(0, Number(start) || 0);
    n = (n === undefined) ? s.length - start : Math.max(0, Number(n) || 0);
    return textWidth(s.substr(start, n), fontOf(this));
  }

  function getNumberOfChars() {
    return isSvg(this) ? textOf(this).length : 0;
  }

  /* ---- getTotalLength / getPointAtLength ---------------------------- *
   *
   * Apple's inline-video cards size their progress ring by asking the
   * <circle> how long it is and making that the dash pattern:
   *
   *   const r = Math.ceil(n.getTotalLength());
   *   n.style.strokeDasharray = r;
   *
   * With no such method the whole card initialiser threw -- 24 times on
   * apple.com (2026-09-09), once per card. Apple catches it, so only the
   * rings were lost, but SVGGeometryElement's two measuring methods were
   * missing for every caller.
   *
   * The shape is measured in its own user coordinate system, which is
   * what the spec asks for: no transform, no viewBox scaling. It becomes
   * a chain of segments -- straight pieces, plus circular arcs kept
   * whole, so a <circle> answers an exact 2*pi*r instead of the
   * perimeter of a many-sided polygon, and a point on it is exact too.
   * Elliptical arcs and the beziers inside a `d` are flattened; a chord
   * approximation's error falls as 1/n^2, so a piece per pixel of
   * control polygon lands far inside the Math.ceil() every caller does
   * anyway. pathLength is deliberately ignored -- browsers return the
   * geometric length here and normalise only when they stroke. */

  var GEOMETRY = { path: 1, rect: 1, circle: 1, ellipse: 1, line: 1,
                   polyline: 1, polygon: 1 };

  function dist(x0, y0, x1, y1) {
    return Math.sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
  }

  /* Pieces to cut a curve of roughly this size into. The ceiling stops a
   * pathological `d` from spending the script timeout in here. */
  function steps(approx) {
    var n = Math.ceil(Math.abs(approx));
    return n < 8 ? 8 : (n > 512 ? 512 : n);
  }

  function lineSeg(x0, y0, x1, y1) {
    return { arc: null, x0: x0, y0: y0, x1: x1, y1: y1,
             len: dist(x0, y0, x1, y1) };
  }

  /* A circular arc (rx === ry, so any x-axis rotation is invisible and
   * has already been folded into t0) kept as one segment. */
  function arcSeg(cx, cy, r, t0, dt) {
    return { arc: { cx: cx, cy: cy, r: r, t0: t0, dt: dt },
             len: Math.abs(r * dt) };
  }

  function segPoint(seg, u) {
    var k = seg.len ? u / seg.len : 0;
    var t;

    if (seg.arc) {
      t = seg.arc.t0 + seg.arc.dt * k;
      return [seg.arc.cx + seg.arc.r * Math.cos(t),
              seg.arc.cy + seg.arc.r * Math.sin(t)];
    }
    return [seg.x0 + (seg.x1 - seg.x0) * k,
            seg.y0 + (seg.y1 - seg.y0) * k];
  }

  function pushCubic(segs, x0, y0, x1, y1, x2, y2, x3, y3) {
    var n = steps(dist(x0, y0, x1, y1) + dist(x1, y1, x2, y2) +
                  dist(x2, y2, x3, y3));
    var px = x0, py = y0;
    var i, t, mt, a, b, c, e, qx, qy;

    for (i = 1; i <= n; i++) {
      t = i / n;
      mt = 1 - t;
      a = mt * mt * mt;
      b = 3 * mt * mt * t;
      c = 3 * mt * t * t;
      e = t * t * t;
      qx = a * x0 + b * x1 + c * x2 + e * x3;
      qy = a * y0 + b * y1 + c * y2 + e * y3;
      segs.push(lineSeg(px, py, qx, qy));
      px = qx;
      py = qy;
    }
  }

  function pushQuad(segs, x0, y0, x1, y1, x2, y2) {
    var n = steps(dist(x0, y0, x1, y1) + dist(x1, y1, x2, y2));
    var px = x0, py = y0;
    var i, t, mt, qx, qy;

    for (i = 1; i <= n; i++) {
      t = i / n;
      mt = 1 - t;
      qx = mt * mt * x0 + 2 * mt * t * x1 + t * t * x2;
      qy = mt * mt * y0 + 2 * mt * t * y1 + t * t * y2;
      segs.push(lineSeg(px, py, qx, qy));
      px = qx;
      py = qy;
    }
  }

  /* An unrotated sweep on the ellipse (cx, cy, rx, ry): one arc segment
   * when it is a circle, flattened when it is not. */
  function pushSweep(segs, cx, cy, rx, ry, t0, dt) {
    var n, i, t, px, py, qx, qy;

    if (!(rx > 0) || !(ry > 0) || !dt) { return; }
    if (rx === ry) {
      segs.push(arcSeg(cx, cy, rx, t0, dt));
      return;
    }
    n = steps(Math.max(rx, ry) * Math.abs(dt));
    px = cx + rx * Math.cos(t0);
    py = cy + ry * Math.sin(t0);
    for (i = 1; i <= n; i++) {
      t = t0 + dt * (i / n);
      qx = cx + rx * Math.cos(t);
      qy = cy + ry * Math.sin(t);
      segs.push(lineSeg(px, py, qx, qy));
      px = qx;
      py = qy;
    }
  }

  function pushArc(segs, x0, y0, rx, ry, phi, fa, fs, x1, y1) {
    var a, n, i, p, px, py;

    /* The spec drops an arc whose endpoints coincide, and draws one with
     * a zero radius as a straight line. */
    if (x0 === x1 && y0 === y1) { return; }
    a = arcCentre(x0, y0, rx, ry, phi, fa, fs, x1, y1);
    if (a === null) {
      segs.push(lineSeg(x0, y0, x1, y1));
      return;
    }
    if (a.rx === a.ry) {
      segs.push(arcSeg(a.cx, a.cy, a.rx, a.t1 + a.rot, a.dt));
      return;
    }
    n = steps(Math.max(a.rx, a.ry) * Math.abs(a.dt));
    px = x0;
    py = y0;
    for (i = 1; i <= n; i++) {
      p = arcPoint(a, a.t1 + a.dt * (i / n));
      segs.push(lineSeg(px, py, p[0], p[1]));
      px = p[0];
      py = p[1];
    }
  }

  /* The same walk as pathBox, but drawing the curves rather than boxing
   * their control points, and tracking the reflected control point that
   * S and T take from the command before them. */
  function pathSegs(d) {
    var toks = pathTokens(d);
    var need = PATH_ARGS;
    var segs = [];
    var i = 0, cmd = '', prev = '', x = 0, y = 0, sx = 0, sy = 0;
    var rx = 0, ry = 0;	/* the previous curve's last control point */
    var rel, n, a, j, up, nx, ny, c1x, c1y, c2x, c2y;

    while (i < toks.length) {
      if (typeof toks[i] === 'string') {
        cmd = toks[i++];
        if (cmd === 'Z' || cmd === 'z') {
          if (x !== sx || y !== sy) { segs.push(lineSeg(x, y, sx, sy)); }
          x = sx;
          y = sy;
          prev = 'Z';
          cmd = '';
          continue;
        }
        continue;
      }
      if (!cmd) { i++; continue; }
      rel = cmd === cmd.toLowerCase();
      up = cmd.toUpperCase();
      n = need[up];
      if (i + n > toks.length) { break; }
      for (j = 0; j < n; j++) {
        if (typeof toks[i + j] !== 'number') { n = -1; break; }
      }
      if (n < 0) { cmd = ''; continue; }
      a = toks.slice(i, i + n);
      i += n;
      switch (up) {
      case 'M':
        x = rel ? x + a[0] : a[0];
        y = rel ? y + a[1] : a[1];
        sx = x;
        sy = y;
        cmd = rel ? 'l' : 'L';	/* implicit lineto pairs follow */
        prev = 'M';
        break;
      case 'L':
        nx = rel ? x + a[0] : a[0];
        ny = rel ? y + a[1] : a[1];
        segs.push(lineSeg(x, y, nx, ny));
        x = nx;
        y = ny;
        prev = 'L';
        break;
      case 'H':
        nx = rel ? x + a[0] : a[0];
        segs.push(lineSeg(x, y, nx, y));
        x = nx;
        prev = 'L';
        break;
      case 'V':
        ny = rel ? y + a[0] : a[0];
        segs.push(lineSeg(x, y, x, ny));
        y = ny;
        prev = 'L';
        break;
      case 'C':
      case 'S':
        if (up === 'C') {
          c1x = rel ? x + a[0] : a[0];
          c1y = rel ? y + a[1] : a[1];
          c2x = rel ? x + a[2] : a[2];
          c2y = rel ? y + a[3] : a[3];
          nx = rel ? x + a[4] : a[4];
          ny = rel ? y + a[5] : a[5];
        } else {
          c1x = (prev === 'C') ? 2 * x - rx : x;
          c1y = (prev === 'C') ? 2 * y - ry : y;
          c2x = rel ? x + a[0] : a[0];
          c2y = rel ? y + a[1] : a[1];
          nx = rel ? x + a[2] : a[2];
          ny = rel ? y + a[3] : a[3];
        }
        pushCubic(segs, x, y, c1x, c1y, c2x, c2y, nx, ny);
        rx = c2x;
        ry = c2y;
        x = nx;
        y = ny;
        prev = 'C';
        break;
      case 'Q':
      case 'T':
        if (up === 'Q') {
          c1x = rel ? x + a[0] : a[0];
          c1y = rel ? y + a[1] : a[1];
          nx = rel ? x + a[2] : a[2];
          ny = rel ? y + a[3] : a[3];
        } else {
          c1x = (prev === 'Q') ? 2 * x - rx : x;
          c1y = (prev === 'Q') ? 2 * y - ry : y;
          nx = rel ? x + a[0] : a[0];
          ny = rel ? y + a[1] : a[1];
        }
        pushQuad(segs, x, y, c1x, c1y, nx, ny);
        rx = c1x;
        ry = c1y;
        x = nx;
        y = ny;
        prev = 'Q';
        break;
      case 'A':
        nx = rel ? x + a[5] : a[5];
        ny = rel ? y + a[6] : a[6];
        pushArc(segs, x, y, a[0], a[1], a[2], a[3] !== 0, a[4] !== 0,
                nx, ny);
        x = nx;
        y = ny;
        prev = 'A';
        break;
      }
    }
    return segs;
  }

  function polySegs(s, close) {
    var v = String(s).split(/[\s,]+/).map(parseFloat);
    var pts = [], segs = [], i;

    for (i = 0; i + 1 < v.length; i += 2) {
      if (isNaN(v[i]) || isNaN(v[i + 1])) { break; }
      pts.push(v[i], v[i + 1]);
    }
    for (i = 2; i < pts.length; i += 2) {
      segs.push(lineSeg(pts[i - 2], pts[i - 1], pts[i], pts[i + 1]));
    }
    if (close && pts.length >= 4) {
      segs.push(lineSeg(pts[pts.length - 2], pts[pts.length - 1],
                        pts[0], pts[1]));
    }
    return segs;
  }

  function rectSegs(el) {
    var x = num(attr(el, 'x'), 0), y = num(attr(el, 'y'), 0);
    var w = num(attr(el, 'width'), 0), h = num(attr(el, 'height'), 0);
    var arx = attr(el, 'rx'), ary = attr(el, 'ry');
    var segs = [], rx, ry, q = Math.PI / 2;

    if (!(w > 0) || !(h > 0)) { return segs; }
    /* Either radius on its own stands in for the other one. */
    rx = (arx === '') ? -1 : Math.abs(num(arx, 0));
    ry = (ary === '') ? -1 : Math.abs(num(ary, 0));
    if (rx < 0) { rx = (ry < 0) ? 0 : ry; }
    if (ry < 0) { ry = rx; }
    rx = Math.min(rx, w / 2);
    ry = Math.min(ry, h / 2);
    if (!(rx > 0) || !(ry > 0)) {
      segs.push(lineSeg(x, y, x + w, y));
      segs.push(lineSeg(x + w, y, x + w, y + h));
      segs.push(lineSeg(x + w, y + h, x, y + h));
      segs.push(lineSeg(x, y + h, x, y));
      return segs;
    }
    /* Clockwise from the top-left corner, the way the spec's equivalent
     * path runs: edge, corner, edge, corner ... */
    segs.push(lineSeg(x + rx, y, x + w - rx, y));
    pushSweep(segs, x + w - rx, y + ry, rx, ry, -q, q);
    segs.push(lineSeg(x + w, y + ry, x + w, y + h - ry));
    pushSweep(segs, x + w - rx, y + h - ry, rx, ry, 0, q);
    segs.push(lineSeg(x + w - rx, y + h, x + rx, y + h));
    pushSweep(segs, x + rx, y + h - ry, rx, ry, q, q);
    segs.push(lineSeg(x, y + h - ry, x, y + ry));
    pushSweep(segs, x + rx, y + ry, rx, ry, 2 * q, q);
    return segs;
  }

  /* The shape as segments, in the order a browser walks it -- the order
   * getPointAtLength() counts in. */
  function elemSegs(el) {
    var segs = [], r, rx, ry;

    switch (nameOf(el)) {
    case 'path':
      return pathSegs(attr(el, 'd'));
    case 'line':
      return [lineSeg(num(attr(el, 'x1'), 0), num(attr(el, 'y1'), 0),
                      num(attr(el, 'x2'), 0), num(attr(el, 'y2'), 0))];
    case 'polyline':
      return polySegs(attr(el, 'points'), false);
    case 'polygon':
      return polySegs(attr(el, 'points'), true);
    case 'rect':
      return rectSegs(el);
    case 'circle':
      r = Math.abs(num(attr(el, 'r'), 0));
      pushSweep(segs, num(attr(el, 'cx'), 0), num(attr(el, 'cy'), 0),
                r, r, 0, 2 * Math.PI);
      return segs;
    case 'ellipse':
      rx = Math.abs(num(attr(el, 'rx'), 0));
      ry = Math.abs(num(attr(el, 'ry'), 0));
      pushSweep(segs, num(attr(el, 'cx'), 0), num(attr(el, 'cy'), 0),
                rx, ry, 0, 2 * Math.PI);
      return segs;
    }
    return segs;
  }

  function isGeometry(el) {
    return isSvg(el) && GEOMETRY[nameOf(el)] === 1;
  }

  function svgPoint(x, y) {
    if (typeof global.DOMPoint === 'function') {
      return new global.DOMPoint(x, y, 0, 1);
    }
    return { x: x, y: y, z: 0, w: 1 };
  }

  function getTotalLength() {
    var segs, total = 0, i;

    if (!isGeometry(this)) { return 0; }
    segs = elemSegs(this);
    for (i = 0; i < segs.length; i++) { total += segs[i].len; }
    return isFinite(total) ? total : 0;
  }

  function getPointAtLength(u) {
    var segs, at, i, p, seg;

    if (!isGeometry(this)) { return svgPoint(0, 0); }
    segs = elemSegs(this);
    if (segs.length === 0) { return svgPoint(0, 0); }
    at = Number(u);
    if (!isFinite(at) || at < 0) { at = 0; }
    for (i = 0; i < segs.length; i++) {
      seg = segs[i];
      if (!isFinite(seg.len)) { break; }
      if (at <= seg.len || i === segs.length - 1) {
        /* Past the end clamps to the last point, as browsers do. */
        p = segPoint(seg, Math.min(at, seg.len));
        return svgPoint(p[0], p[1]);
      }
      at -= seg.len;
    }
    p = segPoint(segs[0], 0);
    return svgPoint(p[0], p[1]);
  }

  /* An accessor that hands the method to SVG elements and nothing to
   * the rest -- `div.getBBox` must stay undefined, that is the feature
   * test the fallbacks key on. */
  function svgMethod(name, fn) {
    markNative(fn);
    if (svgProto) {
      Object.defineProperty(svgProto, name, {
        value: fn, writable: true, enumerable: false, configurable: true
      });
      return;
    }
    Object.defineProperty(proto, name, {
      get: function () {
        return isSvg(this) ? fn : undefined;
      },
      enumerable: false,
      configurable: true
    });
  }

  /* Like svgMethod, but only the shapes answer: these two belong to
   * SVGGeometryElement, so `g.getTotalLength` must stay undefined --
   * that is the feature test a caller keys on. An accessor even on the
   * C side's SVG prototype, since one object serves every SVG tag. */
  function geomMethod(name, fn) {
    markNative(fn);
    Object.defineProperty(svgProto || proto, name, {
      get: function () {
        if (isGeometry(this)) { return fn; }
        /* No element at all as the receiver means the read came from an
         * interface prototype -- SVGGeometryElement.prototype, which in
         * a browser does carry the method, and which the odd library
         * calls through directly. Every real element that is not a
         * shape still gets undefined: that is the feature test. */
        return (this !== null && typeof this === 'object' &&
                this.nodeType === undefined) ? fn : undefined;
      },
      enumerable: false,
      configurable: true
    });
  }

  svgMethod('getBBox', getBBox);
  svgMethod('getComputedTextLength', getComputedTextLength);
  svgMethod('getSubStringLength', getSubStringLength);
  svgMethod('getNumberOfChars', getNumberOfChars);
  geomMethod('getTotalLength', getTotalLength);
  geomMethod('getPointAtLength', getPointAtLength);
})
