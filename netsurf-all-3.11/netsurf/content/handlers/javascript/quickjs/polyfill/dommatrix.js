/* ---- DOMMatrix / DOMMatrixReadOnly -----------------------------------
 *
 * apple.com lazy-loads every image below the hero, and the loader is
 * driven by Apple's own scroll-animation system. That system caches an
 * element's starting transform with
 *
 *     new DOMMatrix(getComputedStyle(el).getPropertyValue("transform"))
 *
 * and DOMMatrix did not exist here, so the constructor call threw
 * "TypeError: not a function" out of updateCachedValuesFromElement().
 * The throw happens inside addEvent(), on the FIRST element registered,
 * which kills the whole registration loop -- so none of the thirteen
 * `picture[data-anim-lazy-image]` elements ever got its onEnterOnce
 * handler, none of them ever had its blank-gif <source data-empty>
 * removed, and every tile below the fold stayed empty. The same stack
 * appears on /mac-mini/ and the other product pages: one missing
 * constructor takes out Apple's animation system site-wide.
 *
 * Storage is the sixteen m11..m44 own properties, column-major exactly as
 * the spec names them (mCR = column C, row R), with a/b/c/d/e/f as
 * accessors onto the 2D six so mutating either side stays consistent.
 * `is2D` is tracked rather than derived: the spec keeps a matrix 3D once
 * a 3D operation has touched it even if the numbers come back flat, and
 * decomposition code branches on it.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, needsCtor = nsk.needsCtor;

  if (!needsCtor('DOMMatrix')) {
    return;
  }

  /* Flat 16, column-major: index(column, row). */
  function idx(c, r) { return (c - 1) * 4 + (r - 1); }

  function identity() {
    return [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
  }

  /* A.mul(B) is the spec's `A.multiply(B)`: B post-multiplies A, so B's
   * transform applies first to a column vector. */
  function mul(a, b) {
    var out = new Array(16), c, r, k, s;
    for (c = 1; c <= 4; c++) {
      for (r = 1; r <= 4; r++) {
        s = 0;
        for (k = 1; k <= 4; k++) {
          s += a[idx(k, r)] * b[idx(c, k)];
        }
        out[idx(c, r)] = s;
      }
    }
    return out;
  }

  function num(v) {
    v = +v;
    return v === v ? v : 0; /* NaN -> 0 */
  }

  /* ---- element access -------------------------------------------- */

  function getElems(m) {
    var out = new Array(16), c, r;
    for (c = 1; c <= 4; c++) {
      for (r = 1; r <= 4; r++) {
        out[idx(c, r)] = num(m['m' + c + '' + r]);
      }
    }
    return out;
  }

  function setElems(m, v, is3D) {
    var c, r;
    for (c = 1; c <= 4; c++) {
      for (r = 1; r <= 4; r++) {
        m['m' + c + '' + r] = v[idx(c, r)];
      }
    }
    if (is3D) {
      m._is2D = false;
    }
    return m;
  }

  /* ---- primitive transforms as flat 16s --------------------------- */

  function mTranslate(x, y, z) {
    var v = identity();
    v[idx(4, 1)] = x; v[idx(4, 2)] = y; v[idx(4, 3)] = z;
    return v;
  }

  function mScale(x, y, z) {
    var v = identity();
    v[idx(1, 1)] = x; v[idx(2, 2)] = y; v[idx(3, 3)] = z;
    return v;
  }

  function mRotateZ(rad) {
    var v = identity(), c = Math.cos(rad), s = Math.sin(rad);
    v[idx(1, 1)] = c; v[idx(1, 2)] = s;
    v[idx(2, 1)] = -s; v[idx(2, 2)] = c;
    return v;
  }

  function mRotateX(rad) {
    var v = identity(), c = Math.cos(rad), s = Math.sin(rad);
    v[idx(2, 2)] = c; v[idx(2, 3)] = s;
    v[idx(3, 2)] = -s; v[idx(3, 3)] = c;
    return v;
  }

  function mRotateY(rad) {
    var v = identity(), c = Math.cos(rad), s = Math.sin(rad);
    v[idx(1, 1)] = c; v[idx(1, 3)] = -s;
    v[idx(3, 1)] = s; v[idx(3, 3)] = c;
    return v;
  }

  /* Rotation of `rad` about the arbitrary unit axis (x, y, z). */
  function mRotateAxis(x, y, z, rad) {
    var len = Math.sqrt(x * x + y * y + z * z);
    if (len === 0) {
      return identity();
    }
    x /= len; y /= len; z /= len;
    var c = Math.cos(rad), s = Math.sin(rad), t = 1 - c;
    var v = identity();
    v[idx(1, 1)] = t * x * x + c;
    v[idx(1, 2)] = t * x * y + s * z;
    v[idx(1, 3)] = t * x * z - s * y;
    v[idx(2, 1)] = t * x * y - s * z;
    v[idx(2, 2)] = t * y * y + c;
    v[idx(2, 3)] = t * y * z + s * x;
    v[idx(3, 1)] = t * x * z + s * y;
    v[idx(3, 2)] = t * y * z - s * x;
    v[idx(3, 3)] = t * z * z + c;
    return v;
  }

  function mSkew(radX, radY) {
    var v = identity();
    v[idx(2, 1)] = Math.tan(radX);
    v[idx(1, 2)] = Math.tan(radY);
    return v;
  }

  function mPerspective(d) {
    var v = identity();
    /* A zero or negative depth is invalid CSS; the spec drops the whole
     * function rather than dividing by zero. */
    if (d > 0) {
      v[idx(3, 4)] = -1 / d;
    }
    return v;
  }

  /* ---- CSS transform-list parsing --------------------------------- */

  var ANGLE = { deg: Math.PI / 180, rad: 1, grad: Math.PI / 200,
                turn: 2 * Math.PI };

  function toRad(tok) {
    var m = /^([+-]?[0-9.eE+-]+)(deg|rad|grad|turn)?$/.exec(tok);
    if (m === null) {
      return null;
    }
    var n = parseFloat(m[1]);
    if (n !== n) {
      return null;
    }
    /* A bare 0 is a legal angle; any other unitless number is not. */
    if (m[2] === undefined) {
      return n === 0 ? 0 : null;
    }
    return n * ANGLE[m[2]];
  }

  function toPx(tok) {
    var m = /^([+-]?[0-9.eE+-]+)(px|%)?$/.exec(tok);
    if (m === null) {
      return null;
    }
    var n = parseFloat(m[1]);
    if (n !== n) {
      return null;
    }
    /* A percentage is invalid in a DOMMatrix by spec, because it needs a
     * box to resolve against -- a real browser never sees one, since its
     * computed `transform` is already serialised as a matrix. Ours is
     * not: html_computed_style_text() answers "none" or nothing, and
     * getPropertyValue() then falls through to the INLINE text, so
     * `style="transform: translate(-50%, 0)"` arrives here verbatim.
     * Throwing on it would put the caller back in the hole this whole
     * section exists to fill, so a percentage counts as zero and the
     * matrix is merely wrong in its translation rather than fatal. */
    if (m[2] === '%') {
      return 0;
    }
    if (m[2] === undefined && n !== 0) {
      return null;
    }
    return n;
  }

  function toNum(tok) {
    var n = parseFloat(tok);
    return (n !== n || !/^[+-]?[0-9.eE+-]+$/.test(tok)) ? null : n;
  }

  /* Returns { v: flat16, is3D: bool }, or null if `str` is not a valid
   * <transform-list>. Callers turn null into a SyntaxError. */
  function parseTransform(str) {
    var v = identity(), is3D = false;
    str = String(str === undefined || str === null ? '' : str);
    /* Comments cannot appear in a serialised computed value and would
     * only be a parsing hazard, so they are not accepted. */
    str = str.replace(/^\s+|\s+$/g, '');
    if (str === '' || str === 'none') {
      return { v: v, is3D: false };
    }

    var re = /([a-zA-Z0-9]+)\s*\(([^()]*)\)\s*/g;
    var consumed = 0, m, i;
    while ((m = re.exec(str)) !== null) {
      if (m.index !== consumed) {
        return null; /* junk between functions */
      }
      consumed = re.lastIndex;

      var fn = m[1].toLowerCase();
      var raw = m[2].replace(/^\s+|\s+$/g, '');
      var args = raw === '' ? [] : raw.split(/\s*,\s*/);
      for (i = 0; i < args.length; i++) {
        args[i] = args[i].replace(/^\s+|\s+$/g, '');
        if (args[i] === '') {
          return null;
        }
      }

      var step = null, n = args.length, a, b, c, d;

      if (fn === 'matrix' && n === 6) {
        step = identity();
        for (i = 0; i < 6; i++) {
          if ((a = toNum(args[i])) === null) { return null; }
          step[[0, 1, 4, 5, 12, 13][i]] = a;
        }
      } else if (fn === 'matrix3d' && n === 16) {
        step = new Array(16);
        for (i = 0; i < 16; i++) {
          if ((a = toNum(args[i])) === null) { return null; }
          step[i] = a;
        }
        is3D = true;
      } else if (fn === 'translate' && (n === 1 || n === 2)) {
        if ((a = toPx(args[0])) === null) { return null; }
        b = n === 2 ? toPx(args[1]) : 0;
        if (b === null) { return null; }
        step = mTranslate(a, b, 0);
      } else if (fn === 'translatex' && n === 1) {
        if ((a = toPx(args[0])) === null) { return null; }
        step = mTranslate(a, 0, 0);
      } else if (fn === 'translatey' && n === 1) {
        if ((a = toPx(args[0])) === null) { return null; }
        step = mTranslate(0, a, 0);
      } else if (fn === 'translatez' && n === 1) {
        if ((a = toPx(args[0])) === null) { return null; }
        step = mTranslate(0, 0, a);
        is3D = true;
      } else if (fn === 'translate3d' && n === 3) {
        a = toPx(args[0]); b = toPx(args[1]); c = toPx(args[2]);
        if (a === null || b === null || c === null) { return null; }
        step = mTranslate(a, b, c);
        is3D = true;
      } else if (fn === 'scale' && (n === 1 || n === 2)) {
        if ((a = toNum(args[0])) === null) { return null; }
        b = n === 2 ? toNum(args[1]) : a;
        if (b === null) { return null; }
        step = mScale(a, b, 1);
      } else if (fn === 'scalex' && n === 1) {
        if ((a = toNum(args[0])) === null) { return null; }
        step = mScale(a, 1, 1);
      } else if (fn === 'scaley' && n === 1) {
        if ((a = toNum(args[0])) === null) { return null; }
        step = mScale(1, a, 1);
      } else if (fn === 'scalez' && n === 1) {
        if ((a = toNum(args[0])) === null) { return null; }
        step = mScale(1, 1, a);
        is3D = true;
      } else if (fn === 'scale3d' && n === 3) {
        a = toNum(args[0]); b = toNum(args[1]); c = toNum(args[2]);
        if (a === null || b === null || c === null) { return null; }
        step = mScale(a, b, c);
        is3D = true;
      } else if (fn === 'rotate' && n === 1) {
        if ((a = toRad(args[0])) === null) { return null; }
        step = mRotateZ(a);
      } else if (fn === 'rotatez' && n === 1) {
        if ((a = toRad(args[0])) === null) { return null; }
        step = mRotateZ(a);
        is3D = true;
      } else if (fn === 'rotatex' && n === 1) {
        if ((a = toRad(args[0])) === null) { return null; }
        step = mRotateX(a);
        is3D = true;
      } else if (fn === 'rotatey' && n === 1) {
        if ((a = toRad(args[0])) === null) { return null; }
        step = mRotateY(a);
        is3D = true;
      } else if (fn === 'rotate3d' && n === 4) {
        a = toNum(args[0]); b = toNum(args[1]); c = toNum(args[2]);
        d = toRad(args[3]);
        if (a === null || b === null || c === null || d === null) {
          return null;
        }
        step = mRotateAxis(a, b, c, d);
        is3D = true;
      } else if (fn === 'skew' && (n === 1 || n === 2)) {
        if ((a = toRad(args[0])) === null) { return null; }
        b = n === 2 ? toRad(args[1]) : 0;
        if (b === null) { return null; }
        step = mSkew(a, b);
      } else if (fn === 'skewx' && n === 1) {
        if ((a = toRad(args[0])) === null) { return null; }
        step = mSkew(a, 0);
      } else if (fn === 'skewy' && n === 1) {
        if ((a = toRad(args[0])) === null) { return null; }
        step = mSkew(0, a);
      } else if (fn === 'perspective' && n === 1) {
        if ((a = toPx(args[0])) === null) { return null; }
        step = mPerspective(a);
        is3D = true;
      } else {
        return null;
      }

      v = mul(v, step);
    }

    if (consumed !== str.length) {
      return null;
    }
    return { v: v, is3D: is3D };
  }

  /* ---- constructors ------------------------------------------------ */

  function initFrom(m, init) {
    var v, i;

    if (init === undefined || init === null) {
      setElems(m, identity());
      return;
    }

    if (typeof init === 'string') {
      var p = parseTransform(init);
      if (p === null) {
        throw new SyntaxError(
          "Failed to construct 'DOMMatrix': " +
          "unable to parse " + init);
      }
      setElems(m, p.v);
      m._is2D = !p.is3D;
      return;
    }

    /* A sequence: 6 numbers for 2D, 16 for 3D. Typed arrays are
     * array-likes here, which is all the spec asks of them. */
    if (typeof init === 'object' && typeof init.length === 'number') {
      if (init.length === 6) {
        v = identity();
        for (i = 0; i < 6; i++) {
          v[[0, 1, 4, 5, 12, 13][i]] = num(init[i]);
        }
        setElems(m, v);
        return;
      }
      if (init.length === 16) {
        v = new Array(16);
        for (i = 0; i < 16; i++) {
          v[i] = num(init[i]);
        }
        setElems(m, v);
        m._is2D = false;
        return;
      }
      throw new TypeError(
        "Failed to construct 'DOMMatrix': " +
        "sequence must have 6 or 16 elements");
    }

    /* A DOMMatrixInit dictionary, or another matrix. */
    if (typeof init === 'object') {
      setElems(m, identity());
      var is2D = init.is2D;
      for (var c = 1; c <= 4; c++) {
        for (var r = 1; r <= 4; r++) {
          var k = 'm' + c + '' + r;
          if (init[k] !== undefined) {
            m[k] = num(init[k]);
          }
        }
      }
      /* a..f win over m11..m42 only where they are actually present;
       * the spec requires the two spellings to agree, and every real
       * caller supplies one or the other. */
      var alias = { a: 'm11', b: 'm12', c: 'm21', d: 'm22',
                    e: 'm41', f: 'm42' };
      for (var key in alias) {
        if (Object.prototype.hasOwnProperty.call(alias, key) &&
            init[key] !== undefined) {
          m[alias[key]] = num(init[key]);
        }
      }
      if (is2D === false) {
        m._is2D = false;
      } else if (is2D === undefined &&
                 (m.m13 || m.m14 || m.m23 || m.m24 || m.m31 || m.m32 ||
                  m.m34 || m.m43 || m.m33 !== 1 || m.m44 !== 1)) {
        m._is2D = false;
      }
      return;
    }

    throw new TypeError("Failed to construct 'DOMMatrix'");
  }

  function DOMMatrixReadOnly(init) {
    /* _is2D is an own data property so it survives structuredClone and
     * so subclass constructors can flip it without an accessor dance. */
    Object.defineProperty(this, '_is2D', {
      value: true, writable: true, configurable: true, enumerable: false
    });
    initFrom(this, init);
  }

  function DOMMatrix(init) {
    DOMMatrixReadOnly.call(this, init);
  }
  DOMMatrix.prototype = Object.create(DOMMatrixReadOnly.prototype);
  DOMMatrix.prototype.constructor = DOMMatrix;

  /* ---- shared prototype members ------------------------------------ */

  var ro = DOMMatrixReadOnly.prototype;

  function alias(name, elem) {
    Object.defineProperty(ro, name, {
      get: function () { return this[elem]; },
      set: function (v) { this[elem] = num(v); },
      configurable: true, enumerable: true
    });
  }
  alias('a', 'm11'); alias('b', 'm12'); alias('c', 'm21');
  alias('d', 'm22'); alias('e', 'm41'); alias('f', 'm42');

  Object.defineProperty(ro, 'is2D', {
    get: function () { return this._is2D !== false; },
    configurable: true, enumerable: true
  });

  Object.defineProperty(ro, 'isIdentity', {
    get: function () {
      var v = getElems(this), i;
      for (i = 0; i < 16; i++) {
        if (v[i] !== ((i % 5 === 0) ? 1 : 0)) {
          return false;
        }
      }
      return true;
    },
    configurable: true, enumerable: true
  });

  function applySelf(m, step, is3D) {
    setElems(m, mul(getElems(m), step), is3D);
    return m;
  }

  /* The non-Self methods are the Self ones on a copy. */
  function copyOf(m) {
    var out = new DOMMatrix();
    setElems(out, getElems(m));
    out._is2D = m._is2D;
    return out;
  }

  var selfMethods = {
    multiplySelf: function (other) {
      var o = (other instanceof DOMMatrixReadOnly) ? other
                                                   : new DOMMatrix(other);
      setElems(this, mul(getElems(this), getElems(o)));
      if (o._is2D === false) {
        this._is2D = false;
      }
      return this;
    },
    preMultiplySelf: function (other) {
      var o = (other instanceof DOMMatrixReadOnly) ? other
                                                   : new DOMMatrix(other);
      setElems(this, mul(getElems(o), getElems(this)));
      if (o._is2D === false) {
        this._is2D = false;
      }
      return this;
    },
    translateSelf: function (tx, ty, tz) {
      tx = num(tx); ty = (ty === undefined) ? 0 : num(ty);
      tz = (tz === undefined) ? 0 : num(tz);
      return applySelf(this, mTranslate(tx, ty, tz), tz !== 0);
    },
    scaleSelf: function (sx, sy, sz, ox, oy, oz) {
      sx = (sx === undefined) ? 1 : num(sx);
      sy = (sy === undefined) ? sx : num(sy);
      sz = (sz === undefined) ? 1 : num(sz);
      ox = num(ox); oy = num(oy); oz = num(oz);
      var v = mTranslate(ox, oy, oz);
      v = mul(v, mScale(sx, sy, sz));
      v = mul(v, mTranslate(-ox, -oy, -oz));
      return applySelf(this, v, sz !== 1 || oz !== 0);
    },
    scale3dSelf: function (s, ox, oy, oz) {
      s = (s === undefined) ? 1 : num(s);
      return selfMethods.scaleSelf.call(this, s, s, s, ox, oy, oz);
    },
    rotateSelf: function (rx, ry, rz) {
      /* One argument rotates about Z -- the 2D case, and by far the
       * common one. Two or three are per-axis degrees. */
      if (ry === undefined && rz === undefined) {
        return applySelf(this, mRotateZ(num(rx) * ANGLE.deg), false);
      }
      rx = num(rx); ry = num(ry);
      if (rz === undefined) { rz = 0; } else { rz = num(rz); }
      var v = mRotateZ(rz * ANGLE.deg);
      v = mul(v, mRotateY(ry * ANGLE.deg));
      v = mul(v, mRotateX(rx * ANGLE.deg));
      return applySelf(this, v, true);
    },
    rotateFromVectorSelf: function (x, y) {
      x = num(x); y = num(y);
      var rad = (x === 0 && y === 0) ? 0 : Math.atan2(y, x);
      return applySelf(this, mRotateZ(rad), false);
    },
    rotateAxisAngleSelf: function (x, y, z, angle) {
      return applySelf(this,
        mRotateAxis(num(x), num(y), num(z), num(angle) * ANGLE.deg),
        true);
    },
    skewXSelf: function (deg) {
      return applySelf(this, mSkew(num(deg) * ANGLE.deg, 0), false);
    },
    skewYSelf: function (deg) {
      return applySelf(this, mSkew(0, num(deg) * ANGLE.deg), false);
    },
    invertSelf: function () {
      var v = invert(getElems(this));
      if (v === null) {
        /* A non-invertible matrix becomes all-NaN and 3D, per spec. */
        setElems(this, [NaN, NaN, NaN, NaN, NaN, NaN, NaN, NaN,
                        NaN, NaN, NaN, NaN, NaN, NaN, NaN, NaN]);
        this._is2D = false;
      } else {
        setElems(this, v);
      }
      return this;
    },
    setMatrixValue: function (str) {
      var p = parseTransform(str);
      if (p === null) {
        throw new SyntaxError('Failed to execute setMatrixValue: ' +
                              'unable to parse ' + str);
      }
      setElems(this, p.v);
      this._is2D = !p.is3D;
      return this;
    },
    flipXSelf: function () {
      return applySelf(this, mScale(-1, 1, 1), false);
    },
    flipYSelf: function () {
      return applySelf(this, mScale(1, -1, 1), false);
    }
  };

  /* 4x4 inverse by cofactor expansion. Returns null when singular. */
  function invert(m) {
    var inv = new Array(16), i, det;

    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] -
             m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
             m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] +
             m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
             m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] -
             m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
             m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] +
              m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
              m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] +
             m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
             m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] -
             m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
             m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] +
             m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
             m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] -
              m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
              m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] -
             m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
             m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] +
             m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
             m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] -
              m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
              m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] +
              m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
              m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] +
             m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
             m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] -
             m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
             m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] +
              m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
              m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] -
              m[4] * m[1] * m[10] + m[4] * m[2] * m[9] +
              m[8] * m[1] * m[6] - m[8] * m[2] * m[5];

    det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (det === 0 || det !== det || !isFinite(det)) {
      return null;
    }
    for (i = 0; i < 16; i++) {
      inv[i] /= det;
    }
    return inv;
  }

  /* Install the Self methods on DOMMatrix and their copying twins on the
   * read-only prototype, where both classes inherit them. */
  var pairs = {
    multiply: 'multiplySelf', translate: 'translateSelf',
    scale: 'scaleSelf', scale3d: 'scale3dSelf', rotate: 'rotateSelf',
    rotateFromVector: 'rotateFromVectorSelf',
    rotateAxisAngle: 'rotateAxisAngleSelf',
    skewX: 'skewXSelf', skewY: 'skewYSelf', inverse: 'invertSelf',
    flipX: 'flipXSelf', flipY: 'flipYSelf'
  };

  (function () {
    var name;
    for (name in selfMethods) {
      if (Object.prototype.hasOwnProperty.call(selfMethods, name)) {
        DOMMatrix.prototype[name] = selfMethods[name];
      }
    }
    for (name in pairs) {
      if (Object.prototype.hasOwnProperty.call(pairs, name)) {
        ro[name] = (function (impl) {
          return function () {
            return impl.apply(copyOf(this), arguments);
          };
        }(selfMethods[pairs[name]]));
      }
    }
  }());

  ro.transformPoint = function (point) {
    var p = point || {};
    var x = num(p.x), y = num(p.y), z = num(p.z);
    var w = (p.w === undefined) ? 1 : num(p.w);
    var v = getElems(this);
    var out = {
      x: v[idx(1, 1)] * x + v[idx(2, 1)] * y +
         v[idx(3, 1)] * z + v[idx(4, 1)] * w,
      y: v[idx(1, 2)] * x + v[idx(2, 2)] * y +
         v[idx(3, 2)] * z + v[idx(4, 2)] * w,
      z: v[idx(1, 3)] * x + v[idx(2, 3)] * y +
         v[idx(3, 3)] * z + v[idx(4, 3)] * w,
      w: v[idx(1, 4)] * x + v[idx(2, 4)] * y +
         v[idx(3, 4)] * z + v[idx(4, 4)] * w
    };
    if (typeof global.DOMPoint === 'function') {
      return new global.DOMPoint(out.x, out.y, out.z, out.w);
    }
    return out;
  };

  ro.toFloat64Array = function () {
    var v = getElems(this);
    return (typeof Float64Array === 'function') ? new Float64Array(v) : v;
  };
  ro.toFloat32Array = function () {
    var v = getElems(this);
    return (typeof Float32Array === 'function') ? new Float32Array(v) : v;
  };

  /* The spec serialises through CSS number rules, which for our purposes
   * means "shortest form that round-trips" -- String() already does that
   * except for the exponent spelling, which no consumer here parses. */
  ro.toString = function () {
    var v = getElems(this), i, parts = [];
    if (this.is2D) {
      var two = [v[idx(1, 1)], v[idx(1, 2)], v[idx(2, 1)],
                 v[idx(2, 2)], v[idx(4, 1)], v[idx(4, 2)]];
      for (i = 0; i < 6; i++) {
        parts.push(String(two[i]));
      }
      return 'matrix(' + parts.join(', ') + ')';
    }
    for (i = 0; i < 16; i++) {
      parts.push(String(v[i]));
    }
    return 'matrix3d(' + parts.join(', ') + ')';
  };

  ro.toJSON = function () {
    var out = { is2D: this.is2D, isIdentity: this.isIdentity }, c, r, k;
    for (c = 1; c <= 4; c++) {
      for (r = 1; r <= 4; r++) {
        k = 'm' + c + '' + r;
        out[k] = this[k];
      }
    }
    out.a = this.a; out.b = this.b; out.c = this.c;
    out.d = this.d; out.e = this.e; out.f = this.f;
    return out;
  };

  /* ---- statics ------------------------------------------------------ */

  function fromMatrix(other) {
    return new this(other || {});
  }
  function fromFloat32Array(a) { return new this(a); }
  function fromFloat64Array(a) { return new this(a); }

  DOMMatrix.fromMatrix = fromMatrix;
  DOMMatrix.fromFloat32Array = fromFloat32Array;
  DOMMatrix.fromFloat64Array = fromFloat64Array;
  DOMMatrixReadOnly.fromMatrix = fromMatrix;
  DOMMatrixReadOnly.fromFloat32Array = fromFloat32Array;
  DOMMatrixReadOnly.fromFloat64Array = fromFloat64Array;

  def('DOMMatrixReadOnly', DOMMatrixReadOnly);
  def('DOMMatrix', DOMMatrix);
  /* The legacy names are the same object everywhere else, and feature
   * tests still walk `DOMMatrix || WebKitCSSMatrix || CSSMatrix` -- the
   * apple.com bundle does exactly that. */
  def('WebKitCSSMatrix', DOMMatrix);
  def('CSSMatrix', DOMMatrix);
})
