/* ---- CSS.supports --------------------------------------------------- *
 * NOT the implementation the port runs: CSS.bnd provides the operation
 * natively, and the install below is guarded on its absence, so this code
 * only ever runs where the binding is missing -- which today means
 * tools/polyfilltest.mjs. Kept, and kept in step with CSS.bnd, because
 * that harness is where the condition grammar is cheap to exercise; but a
 * fix made here alone changes nothing on the device.
 *
 * Google's bundle calls it during boot and took the whole script down
 * with "supports is not a function" -- the CSS namespace is published by
 * the IDL as an interface object, so the name resolves and only the
 * operation is missing, which is the one shape a `typeof CSS` guard does
 * not catch.
 *
 * The answer is not guessed. Setting the declaration on a throwaway
 * element runs libcss's own property parser, so what comes back out is
 * exactly what this engine supports -- no table to keep in sync, and no
 * lying about `display: grid` either way. selector() is answered the same
 * way, by handing the selector to querySelector and seeing whether the
 * selector engine takes it.
 *
 * The condition grammar is parsed in full: `not`, `and`, `or`, nested
 * parentheses, selector(), font-tech(), font-format(), and
 * <general-enclosed> (any other function, which is syntactically fine but
 * of unknown meaning).
 *
 * Evaluation is three-valued -- true, false, and null for "unknown" --
 * because two-valued logic gets `not <general-enclosed>` wrong: an
 * unrecognised thing is not a thing known to be unsupported, so negating
 * it must not manufacture a true. CSS.supports reports true only for a
 * definite true, so unknown falls out as a conservative no, which sends
 * the page down a fallback that works.
 */

/* Webfont loading is not wired up in this frontend, so no font technology
 * and no font format is supported. Kept as lists rather than a flat false
 * so the answer moves with the engine if that changes. */
(function (global, nsk) {
  "use strict";

  var CSS_FONT_TECHS = [];
  var CSS_FONT_FORMATS = [];

  /* Thrown for a condition that does not match the grammar at all. Invalid
   * is not the same as unknown: it is false outright, and it does not
   * become true under `not`. */
  function csFail() {
    throw new Error('invalid supports condition');
  }

  function csIsWs(c) {
    return c === ' ' || c === '\t' || c === '\r' || c === '\n' || c === '\f';
  }

  function csSkipWs(p) {
    while (p.i < p.s.length && csIsWs(p.s.charAt(p.i))) {
      p.i++;
    }
  }

  /* Index just past the string starting at i (which is its quote). */
  function csSkipString(s, i) {
    var q = s.charAt(i), c;

    i++;
    while (i < s.length) {
      c = s.charAt(i);
      if (c === '\\') {
        i += 2;
        continue;
      }
      i++;
      if (c === q) {
        return i;
      }
    }
    return i;
  }

  /* Consume a balanced (...) at p.i and return what is inside it. Strings
   * and escapes are skipped so a paren or quote in a value cannot throw the
   * nesting off. */
  function csBlock(p) {
    var s = p.s, depth = 0, start = p.i + 1, c;

    if (s.charAt(p.i) !== '(') {
      csFail();
    }
    while (p.i < s.length) {
      c = s.charAt(p.i);
      if (c === '\\') {
        p.i += 2;
        continue;
      }
      if (c === '"' || c === '\'') {
        p.i = csSkipString(s, p.i);
        continue;
      }
      if (c === '(') {
        depth++;
      } else if (c === ')') {
        depth--;
        if (depth === 0) {
          p.i++;
          return s.substring(start, p.i - 1);
        }
      }
      p.i++;
    }
    csFail();
  }

  /* Offset of the first colon that is not inside parens or a string, or -1.
   * This is what separates a declaration from a nested condition:
   * `(display: grid)` has one, `(selector(:hover))` does not. */
  function csTopLevelColon(s) {
    var i = 0, depth = 0, c;

    while (i < s.length) {
      c = s.charAt(i);
      if (c === '\\') {
        i += 2;
        continue;
      }
      if (c === '"' || c === '\'') {
        i = csSkipString(s, i);
        continue;
      }
      if (c === '(') {
        depth++;
      } else if (c === ')') {
        depth--;
      } else if (c === ':' && depth === 0) {
        return i;
      }
      i++;
    }
    return -1;
  }

  /* `not`, `and` and `or` are ident tokens: `not(x)` is a function token
   * instead, so a following '(' must not be taken as the keyword. */
  function csKeyword(p, kw) {
    var s = p.s, end = p.i + kw.length;

    if (s.substr(p.i, kw.length).toLowerCase() !== kw) {
      return false;
    }
    if (end < s.length && !csIsWs(s.charAt(end)) && s.charAt(end) !== '(') {
      return false;
    }
    if (end < s.length && s.charAt(end) === '(') {
      return false;
    }
    p.i = end;
    return true;
  }

  function csNot(v) {
    return v === null ? null : !v;
  }

  function csAnd(a, b) {
    if (a === false || b === false) {
      return false;
    }
    return (a === null || b === null) ? null : true;
  }

  function csOr(a, b) {
    if (a === true || b === true) {
      return true;
    }
    return (a === null || b === null) ? null : false;
  }

  function csIdentIn(inner, list) {
    var t = inner.trim().toLowerCase(), i;

    for (i = 0; i < list.length; i++) {
      if (list[i] === t) {
        return true;
      }
    }
    return false;
  }

  /* Ask the selector engine, the same way the declaration case asks the
   * property parser: an unparseable selector throws, a usable one does not.
   * Matching nothing is not the question -- being understood is. */
  function cssSupportsSelector(sel) {
    var doc = global.document, probe;

    if (sel === '') {
      return false;
    }
    try {
      probe = doc.createElement('div');
      if (probe && typeof probe.querySelector === 'function') {
        probe.querySelector(sel);
        return true;
      }
      if (typeof doc.querySelector === 'function') {
        doc.querySelector(sel);
        return true;
      }
    } catch (e) {
      return false;
    }
    /* No selector engine reachable: unknown, not unsupported. */
    return null;
  }

  /* What a plain (...) contains: a declaration, a nested condition, or
   * something with no meaning here. */
  function csParenContents(inner) {
    var t = inner.trim(), ci;

    if (t === '') {
      return null;
    }
    ci = csTopLevelColon(t);
    if (ci >= 0) {
      return cssSupportsPair(t.substring(0, ci).trim(),
                             t.substring(ci + 1).trim());
    }
    try {
      return csParseWhole(t);
    } catch (e) {
      /* <general-enclosed>: syntactically acceptable, meaning unknown. */
      return null;
    }
  }

  function csInParens(p) {
    var s = p.s, m, name, inner;

    csSkipWs(p);
    if (s.charAt(p.i) === '(') {
      return csParenContents(csBlock(p));
    }
    m = /^(-?[_a-zA-Z\u0080-\uFFFF][-_a-zA-Z0-9\u0080-\uFFFF]*)\(/
        .exec(s.substring(p.i));
    if (m === null) {
      csFail();
    }
    name = m[1].toLowerCase();
    p.i += m[1].length;
    inner = csBlock(p);
    if (name === 'selector') {
      return cssSupportsSelector(inner.trim());
    }
    if (name === 'font-tech') {
      return csIdentIn(inner, CSS_FONT_TECHS);
    }
    if (name === 'font-format') {
      return csIdentIn(inner, CSS_FONT_FORMATS);
    }
    /* <general-enclosed>: an unknown function is not an error. */
    return null;
  }

  /* not <in-parens> | <in-parens> [ and <in-parens> ]* | <in-parens>
   * [ or <in-parens> ]*  -- and/or may not be mixed without parens. */
  function csCondition(p) {
    var res, op = '';

    csSkipWs(p);
    if (csKeyword(p, 'not')) {
      return csNot(csInParens(p));
    }
    res = csInParens(p);
    for (;;) {
      csSkipWs(p);
      if (p.i >= p.s.length) {
        return res;
      }
      if (csKeyword(p, 'and')) {
        if (op === 'or') {
          csFail();
        }
        op = 'and';
        res = csAnd(res, csInParens(p));
      } else if (csKeyword(p, 'or')) {
        if (op === 'and') {
          csFail();
        }
        op = 'or';
        res = csOr(res, csInParens(p));
      } else {
        csFail();
      }
    }
  }

  function csParseWhole(text) {
    var p = { s: text, i: 0 }, v;

    v = csCondition(p);
    csSkipWs(p);
    if (p.i < p.s.length) {
      csFail();
    }
    return v;
  }

  function cssSupportsPair(prop, val) {
    var el, st, got;

    if (prop === '' || val === '') {
      return false;
    }
    try {
      el = global.document.createElement('div');
      st = el.style;
      if (typeof st.setProperty === 'function') {
        st.setProperty(prop, val);
        got = st.getPropertyValue(prop);
      } else {
        st[prop] = val;
        got = st[prop];
      }
      return typeof got === 'string' && got !== '';
    } catch (e) {
      return false;
    }
  }

  function cssSupports(a, b) {
    var text, ci;

    if (arguments.length >= 2) {
      return cssSupportsPair(String(a).trim(), String(b).trim());
    }

    text = String(a);

    try {
      /* Only a definite true is a yes: unknown and invalid both report
       * false, which is the answer that keeps a page on its fallback. */
      if (csParseWhole(text) === true) {
        return true;
      }
    } catch (e) {
      /* Not a condition. Step 2 below is still owed an answer. */
    }

    /* CSSOM: the one-argument form is a <supports-condition> OR, failing
     * that, a bare <declaration> -- `CSS.supports("aspect-ratio: 1")`, with
     * no parentheses at all, is the spelling every feature test in the wild
     * actually uses. Without this it threw out of csInParens() and reported
     * false for everything: Discourse's browser-detect.js asks exactly that,
     * decided discuss.codemirror.net was running an unsupported browser and
     * served the crawler HTML instead of booting Ember. A colon inside
     * parentheses does not count, so `not (display: grid)` stays a condition
     * that answered false rather than becoming a declaration. */
    ci = csTopLevelColon(text);
    if (ci < 0) {
      return false;
    }
    return cssSupportsPair(text.substring(0, ci).trim(),
                           text.substring(ci + 1).trim()) === true;
  }

  return { cssSupports: cssSupports };
})
