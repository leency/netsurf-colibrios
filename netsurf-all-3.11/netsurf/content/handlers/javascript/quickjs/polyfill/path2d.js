/* ---- Path2D ------------------------------------------------------ *
 *
 * The 2D context here implements every path primitive natively -- moveTo,
 * arc, ellipse, bezierCurveTo, the lot -- and Path2D is nothing more than
 * those calls recorded instead of performed. So it is built here: a
 * command list, replayed onto the context at fill/stroke/clip time.
 *
 * It has to exist. `new Path2D(...)` at module scope is a ReferenceError
 * that takes the whole bundle with it, and the constructor is how icon
 * sprites and chart libraries draw: they hold an SVG path string and hand
 * it straight to the canvas. That string is parsed here, arcs included --
 * an `A` command becomes ctx.ellipse() through the endpoint-to-centre
 * conversion in the SVG spec's implementation notes (F.6.5).
 *
 * Deliberate deviation: replaying a Path2D calls beginPath(), so it
 * discards whatever the context had built up in its own current default
 * path. A real implementation keeps the two apart. Nothing mixes the two
 * styles in one drawing -- code that uses Path2D uses it for everything --
 * and keeping them apart would mean re-recording every native path call.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, defOn = nsk.defOn, describe = nsk.describe,
      needsCtor = nsk.needsCtor, warn = nsk.warn;

  if (!needsCtor('Path2D')) {
    return;
  }

  var TAU = Math.PI * 2;

  /* ---- SVG path data ------------------------------------------- */

  /* One number, in any of the forms the grammar allows: leading sign,
   * no integer part (".5"), exponent, and no separator at all before a
   * sign or a second dot ("10-5" is two numbers, "1.5.5" as well). */
  function pathNumbers(str) {
    var re = /[+-]?(?:\d*\.\d+|\d+\.?)(?:[eE][+-]?\d+)?/g;
    var out = [];
    var m;

    while ((m = re.exec(str)) !== null) {
      out.push(parseFloat(m[0]));
    }
    return out;
  }

  /* Endpoint arc -> centre parameterisation, then ctx.ellipse().
   * Straight out of the SVG 1.1 implementation notes: correct the radii,
   * solve for the centre in the rotated frame, then recover the angles. */
  function arcToEllipse(ops, x1, y1, rx, ry, phiDeg, largeArc, sweep,
                        x2, y2) {
    var phi = phiDeg * Math.PI / 180;
    var cosPhi = Math.cos(phi);
    var sinPhi = Math.sin(phi);
    var dx2 = (x1 - x2) / 2;
    var dy2 = (y1 - y2) / 2;
    var x1p, y1p, lambda, sign, num, den, coef, cxp, cyp, cx, cy;
    var theta1, dtheta, ux, uy, vx, vy, n, p;

    /* A zero radius, or no movement at all, degenerates to a line. */
    rx = Math.abs(rx);
    ry = Math.abs(ry);
    if (rx === 0 || ry === 0 || (x1 === x2 && y1 === y2)) {
      ops.push(['lineTo', x2, y2]);
      return;
    }

    x1p = cosPhi * dx2 + sinPhi * dy2;
    y1p = -sinPhi * dx2 + cosPhi * dy2;

    /* Radii too small to reach the endpoint are scaled up until they
     * exactly do (the spec's "correction of out-of-range radii"). */
    lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lambda > 1) {
      var s = Math.sqrt(lambda);
      rx = rx * s;
      ry = ry * s;
    }

    num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
    den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
    if (den === 0) {
      ops.push(['lineTo', x2, y2]);
      return;
    }
    if (num < 0) {
      num = 0;
    }
    sign = (largeArc === sweep) ? -1 : 1;
    coef = sign * Math.sqrt(num / den);

    cxp = coef * (rx * y1p / ry);
    cyp = coef * (-ry * x1p / rx);

    cx = cosPhi * cxp - sinPhi * cyp + (x1 + x2) / 2;
    cy = sinPhi * cxp + cosPhi * cyp + (y1 + y2) / 2;

    ux = (x1p - cxp) / rx;
    uy = (y1p - cyp) / ry;
    vx = (-x1p - cxp) / rx;
    vy = (-y1p - cyp) / ry;

    n = Math.sqrt(ux * ux + uy * uy);
    theta1 = (uy < 0 ? -1 : 1) * Math.acos(Math.max(-1, Math.min(1,
        n === 0 ? 1 : ux / n)));

    n = Math.sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
    p = ux * vx + uy * vy;
    dtheta = (ux * vy - uy * vx < 0 ? -1 : 1) * Math.acos(Math.max(-1,
        Math.min(1, n === 0 ? 1 : p / n)));

    if (!sweep && dtheta > 0) {
      dtheta -= TAU;
    } else if (sweep && dtheta < 0) {
      dtheta += TAU;
    }

    ops.push(['ellipse', cx, cy, rx, ry, phi, theta1, theta1 + dtheta,
              dtheta < 0]);
  }

  /* Parse SVG path data into recorded commands.
   *
   * A malformed tail is dropped rather than thrown on, which is what the
   * SVG error handling says to do (render up to the error) and what
   * matters here: a font-icon sprite with one bad glyph should still
   * draw the other twenty. */
  function parsePathData(d, ops) {
    var re = /([MmZzLlHhVvCcSsQqTtAa])([^MmZzLlHhVvCcSsQqTtAa]*)/g;
    var cx = 0, cy = 0;          /* current point */
    var sx = 0, sy = 0;          /* start of the current subpath */
    var px = 0, py = 0;          /* last control point, for S/T */
    var lastCmd = '';
    var m, cmd, a, i, rel, x, y, x1, y1, x2, y2;

    while ((m = re.exec(String(d))) !== null) {
      cmd = m[1];
      a = pathNumbers(m[2]);
      rel = (cmd >= 'a' && cmd <= 'z');
      i = 0;

      switch (cmd.toUpperCase()) {
      case 'M':
        /* Only the first pair is a move; the rest are implicit
         * linetos, and they inherit the command's case. */
        while (i + 1 < a.length) {
          x = rel ? cx + a[i] : a[i];
          y = rel ? cy + a[i + 1] : a[i + 1];
          if (i === 0) {
            ops.push(['moveTo', x, y]);
            sx = x;
            sy = y;
          } else {
            ops.push(['lineTo', x, y]);
          }
          cx = px = x;
          cy = py = y;
          i += 2;
        }
        break;

      case 'L':
        while (i + 1 < a.length) {
          x = rel ? cx + a[i] : a[i];
          y = rel ? cy + a[i + 1] : a[i + 1];
          ops.push(['lineTo', x, y]);
          cx = px = x;
          cy = py = y;
          i += 2;
        }
        break;

      case 'H':
        while (i < a.length) {
          x = rel ? cx + a[i] : a[i];
          ops.push(['lineTo', x, cy]);
          cx = px = x;
          py = cy;
          i += 1;
        }
        break;

      case 'V':
        while (i < a.length) {
          y = rel ? cy + a[i] : a[i];
          ops.push(['lineTo', cx, y]);
          cy = py = y;
          px = cx;
          i += 1;
        }
        break;

      case 'C':
        while (i + 5 < a.length) {
          x1 = rel ? cx + a[i] : a[i];
          y1 = rel ? cy + a[i + 1] : a[i + 1];
          x2 = rel ? cx + a[i + 2] : a[i + 2];
          y2 = rel ? cy + a[i + 3] : a[i + 3];
          x = rel ? cx + a[i + 4] : a[i + 4];
          y = rel ? cy + a[i + 5] : a[i + 5];
          ops.push(['bezierCurveTo', x1, y1, x2, y2, x, y]);
          px = x2;
          py = y2;
          cx = x;
          cy = y;
          i += 6;
        }
        break;

      case 'S':
        while (i + 3 < a.length) {
          /* The first control point is the reflection of the previous
           * one -- but only after another cubic; otherwise it is the
           * current point. */
          if (lastCmd === 'C' || lastCmd === 'S') {
            x1 = 2 * cx - px;
            y1 = 2 * cy - py;
          } else {
            x1 = cx;
            y1 = cy;
          }
          x2 = rel ? cx + a[i] : a[i];
          y2 = rel ? cy + a[i + 1] : a[i + 1];
          x = rel ? cx + a[i + 2] : a[i + 2];
          y = rel ? cy + a[i + 3] : a[i + 3];
          ops.push(['bezierCurveTo', x1, y1, x2, y2, x, y]);
          px = x2;
          py = y2;
          cx = x;
          cy = y;
          i += 4;
        }
        break;

      case 'Q':
        while (i + 3 < a.length) {
          x1 = rel ? cx + a[i] : a[i];
          y1 = rel ? cy + a[i + 1] : a[i + 1];
          x = rel ? cx + a[i + 2] : a[i + 2];
          y = rel ? cy + a[i + 3] : a[i + 3];
          ops.push(['quadraticCurveTo', x1, y1, x, y]);
          px = x1;
          py = y1;
          cx = x;
          cy = y;
          i += 4;
        }
        break;

      case 'T':
        while (i + 1 < a.length) {
          if (lastCmd === 'Q' || lastCmd === 'T') {
            x1 = 2 * cx - px;
            y1 = 2 * cy - py;
          } else {
            x1 = cx;
            y1 = cy;
          }
          x = rel ? cx + a[i] : a[i];
          y = rel ? cy + a[i + 1] : a[i + 1];
          ops.push(['quadraticCurveTo', x1, y1, x, y]);
          px = x1;
          py = y1;
          cx = x;
          cy = y;
          i += 2;
        }
        break;

      case 'A':
        while (i + 6 < a.length) {
          x = rel ? cx + a[i + 5] : a[i + 5];
          y = rel ? cy + a[i + 6] : a[i + 6];
          arcToEllipse(ops, cx, cy, a[i], a[i + 1], a[i + 2],
                       a[i + 3] !== 0, a[i + 4] !== 0, x, y);
          cx = px = x;
          cy = py = y;
          i += 7;
        }
        break;

      case 'Z':
        ops.push(['closePath']);
        cx = px = sx;
        cy = py = sy;
        break;
      }

      lastCmd = cmd.toUpperCase();
    }
  }

  /* ---- the interface --------------------------------------------- */

  function Path2D(arg) {
    if (!(this instanceof Path2D)) {
      throw new TypeError(
          "Failed to construct 'Path2D': please use the 'new' operator");
    }
    this._ops = [];

    /* First Path2D on the page: now there is certainly a document, and
     * the interface objects are installed, so the context prototype can
     * be reached and taught to accept one. */
    reachContextProto();

    if (arg === undefined || arg === null) {
      return;
    }
    if (arg instanceof Path2D) {
      this._ops = arg._ops.slice(0);
    } else {
      parsePathData(arg, this._ops);
    }
  }

  /* Every path-building method is the recorded form of the context's
   * own, with the same argument list, so they are generated. */
  var recorded = {
    moveTo: 2, lineTo: 2, quadraticCurveTo: 4, bezierCurveTo: 6,
    arcTo: 5, rect: 4, arc: 6, ellipse: 8, closePath: 0
  };

  Object.keys(recorded).forEach(function (name) {
    Path2D.prototype[name] = function () {
      var op = [name];
      var i;

      /* arc()/ellipse() have a trailing optional anticlockwise flag;
       * pass through exactly what the caller gave. */
      for (i = 0; i < arguments.length && i < recorded[name] + 1; i++) {
        op.push(arguments[i]);
      }
      this._ops.push(op);
      return undefined;
    };
  });

  /* roundRect is not in the context binding, so it is drawn here out of
   * lines and arcs. Only the uniform-radius forms sites actually use are
   * honoured; a per-corner list takes its first entry. */
  Path2D.prototype.roundRect = function (x, y, w, h, radii) {
    var r = radii;
    var max;

    if (r === undefined || r === null) {
      r = 0;
    }
    if (typeof r === 'object' && typeof r.length === 'number') {
      r = r.length > 0 ? r[0] : 0;
    }
    if (typeof r === 'object') {
      r = r.x || 0;
    }
    r = Math.abs(Number(r) || 0);
    max = Math.min(Math.abs(w), Math.abs(h)) / 2;
    if (r > max) {
      r = max;
    }

    if (r === 0) {
      this._ops.push(['rect', x, y, w, h]);
      return;
    }

    this._ops.push(['moveTo', x + r, y]);
    this._ops.push(['lineTo', x + w - r, y]);
    this._ops.push(['arcTo', x + w, y, x + w, y + r, r]);
    this._ops.push(['lineTo', x + w, y + h - r]);
    this._ops.push(['arcTo', x + w, y + h, x + w - r, y + h, r]);
    this._ops.push(['lineTo', x + r, y + h]);
    this._ops.push(['arcTo', x, y + h, x, y + h - r, r]);
    this._ops.push(['lineTo', x, y + r]);
    this._ops.push(['arcTo', x, y, x + r, y, r]);
    this._ops.push(['closePath']);
  };

  /* addPath(path, transform): the transform is applied by wrapping the
   * added commands in a context transform rather than by transforming
   * the points, which is the only way an arc survives a skew. */
  Path2D.prototype.addPath = function (path, transform) {
    if (!(path instanceof Path2D)) {
      return;
    }
    if (transform && typeof transform === 'object') {
      this._ops.push(['__transform',
                      transform.a !== undefined ? transform.a : transform.m11,
                      transform.b !== undefined ? transform.b : transform.m12,
                      transform.c !== undefined ? transform.c : transform.m21,
                      transform.d !== undefined ? transform.d : transform.m22,
                      transform.e !== undefined ? transform.e : transform.m41,
                      transform.f !== undefined ? transform.f : transform.m42]);
      this._ops = this._ops.concat(path._ops);
      this._ops.push(['__untransform']);
    } else {
      this._ops = this._ops.concat(path._ops);
    }
  };

  /* Replay onto a context. The transform markers use save/restore: the
   * current path is not part of the drawing state, so restoring the
   * matrix mid-path leaves the points already added where they are --
   * which is exactly the semantics addPath needs. */
  function replay(ctx, path) {
    var ops = path._ops;
    var i, op, a;

    ctx.beginPath();
    for (i = 0; i < ops.length; i++) {
      op = ops[i];
      a = op.slice(1);

      try {
        if (op[0] === '__transform') {
          ctx.save();
          ctx.transform(a[0] || 0, a[1] || 0, a[2] || 0,
                        a[3] || 0, a[4] || 0, a[5] || 0);
        } else if (op[0] === '__untransform') {
          ctx.restore();
        } else {
          ctx[op[0]].apply(ctx, a);
        }
      } catch (e) {
        /* One bad command must not lose the rest of the drawing. */
      }
    }
  }

  def('Path2D', Path2D);

  /* ---- teaching the context to take one ------------------------- *
   *
   * The context prototype is not reachable from a global -- there is no
   * window.CanvasRenderingContext2D -- so it has to be taken from a
   * context, and getting one costs a canvas element and its bitmap.
   *
   * So it is done lazily, from the Path2D constructor: at the time this
   * file runs there is no document to make a canvas from and no
   * HTMLCanvasElement interface object either (generics.js installs
   * those after the polyfill), and wiring it up here found neither --
   * which left fill(path) calling the native fill with an object it
   * ignored, and a page's canvas silently blank.
   */
  var patchTried = false;

  function reachContextProto() {
    var probe, pctx, nativeGetContext;

    if (patchTried) {
      return;
    }
    patchTried = true;

    try {
      if (global.HTMLCanvasElement &&
          global.HTMLCanvasElement.prototype &&
          typeof global.HTMLCanvasElement.prototype.getContext ===
              'function') {
        /* Cheapest route: no bitmap at all. Wrap getContext and patch
         * the prototype of the first context anyone asks for -- which
         * covers contexts made before this ran, since the patch lands
         * on the shared prototype. */
        nativeGetContext = global.HTMLCanvasElement.prototype.getContext;

        defOn(global.HTMLCanvasElement.prototype, 'getContext',
              function (type) {
          var ctx = nativeGetContext.apply(this, arguments);

          if (ctx && String(type).toLowerCase() === '2d') {
            patchContextProto(Object.getPrototypeOf(ctx));
          }
          return ctx;
        });
      }

      /* Belt and braces: a context may already exist (the page called
       * getContext before constructing its first Path2D), and the
       * wrapper above would never see it. One 1x1 canvas settles it. */
      if (global.document &&
          typeof global.document.createElement === 'function') {
        probe = global.document.createElement('canvas');
        if (probe && typeof probe.getContext === 'function') {
          probe.width = 1;
          probe.height = 1;
          pctx = probe.getContext('2d');
          if (pctx) {
            patchContextProto(Object.getPrototypeOf(pctx));
          }
        }
      }
    } catch (e) {
      warn('Path2D: could not reach the 2D context prototype: ' +
           describe(e));
    }
  }

  function patchContextProto(proto) {
    if (!proto || proto.__nsPath2D) {
      return;
    }
    try {
      Object.defineProperty(proto, '__nsPath2D',
                            { value: true, configurable: true });
    } catch (e) {
      proto.__nsPath2D = true;
    }

    /* fill(path?, rule?), stroke(path?), clip(path?, rule?) and the two
     * hit tests all take the path as a leading argument. Drop it, having
     * replayed it, and hand the rest to the native method. */
    ['fill', 'stroke', 'clip', 'isPointInPath', 'isPointInStroke'
    ].forEach(function (name) {
      var nativeFn = proto[name];

      if (typeof nativeFn !== 'function') {
        return;
      }
      defOn(proto, name, function () {
        var args = Array.prototype.slice.call(arguments);

        if (args.length > 0 && args[0] instanceof Path2D) {
          replay(this, args.shift());
        }
        return nativeFn.apply(this, args);
      });
    });
  }
})
