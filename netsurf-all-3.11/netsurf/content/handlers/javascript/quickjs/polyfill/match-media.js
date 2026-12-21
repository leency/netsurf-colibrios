/* ---- matchMedia -------------------------------------------------- *
 * A real evaluator over the viewport. The old stub answered false to
 * every query, and sites that pick their layout branch through
 * matchMedia (meta.com's Comet: no breakpoint matched -> no section is
 * ever rendered, page stays a 4000px empty placeholder) built nothing.
 * Width/height come from innerWidth/innerHeight; discrete features
 * answer as the desktop UA this port is: fine pointer, hover, light,
 * no reduced-motion, 1dppx. Unknown features make their query false,
 * like a browser's `not all`. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  if (!global.matchMedia) {
    var mqLists = [];               /* live MediaQueryLists, for change events */
    var mqEvent = null;             /* MediaQueryListEvent, once defined */
    var mqResizeHooked = false;

    function mqLen(v) {
      var m = /^(-?\d+(?:\.\d+)?)\s*(px|em|rem|vw|vh)?$/.exec(String(v).trim());
      if (!m) return null;
      var n = parseFloat(m[1]);
      /* unitless nonzero is invalid per spec, but be lenient: treat as px */
      if (m[2] === 'em' || m[2] === 'rem') n *= 16;
      else if (m[2] === 'vw') n = n * global.innerWidth / 100;
      else if (m[2] === 'vh') n = n * global.innerHeight / 100;
      return n;
    }
    function mqRatio(v) {
      var m = /^(\d+(?:\.\d+)?)\s*(?:\/\s*(\d+(?:\.\d+)?))?$/.exec(String(v).trim());
      if (!m) return null;
      return parseFloat(m[1]) / (m[2] ? parseFloat(m[2]) : 1);
    }
    function mqRes(v) {
      var m = /^(\d+(?:\.\d+)?)\s*(dppx|x|dpi|dpcm)?$/.exec(String(v).trim());
      if (!m) return null;
      var n = parseFloat(m[1]);
      if (m[2] === 'dpi') n /= 96;
      else if (m[2] === 'dpcm') n /= 37.795;
      return n;
    }
    /* one (feature: value) / (feature) / range term; null = unknown */
    function mqFeature(s) {
      var name, val = null, m;
      /* level-4 range syntax: "width >= 800px", "400px < width" */
      if (s.indexOf(':') < 0 && /[<>=]/.test(s)) {
        var dims = { width: global.innerWidth, height: global.innerHeight,
                     'aspect-ratio': global.innerWidth / global.innerHeight };
        m = /^([\w-]+|[^<>=\s]+)\s*(<=|>=|<|>|=)\s*(.+)$/.exec(s.trim());
        if (!m) return null;
        var lhs = m[1], op = m[2], rhs = m[3].trim(), cur, lim, flip = false;
        /* value on the left: "400px < width [< 900px]" */
        if (!(lhs in dims)) {
          var m2 = /^([\w-]+)\s*(?:(<=|>=|<|>)\s*(.+))?$/.exec(rhs);
          if (!m2 || !(m2[1] in dims)) return null;
          cur = dims[m2[1]];
          lim = lhs === 'aspect-ratio' ? mqRatio(lhs) : mqLen(lhs);
          if (lim === null) return null;
          var left = op === '<'  ? lim <  cur : op === '<=' ? lim <= cur :
                     op === '>'  ? lim >  cur : op === '>=' ? lim >= cur :
                     lim === cur;
          if (!left) return false;
          if (m2[2]) {  /* double range: evaluate the right half too */
            var lim2 = m2[1] === 'aspect-ratio' ? mqRatio(m2[3]) : mqLen(m2[3]);
            if (lim2 === null) return null;
            return m2[2] === '<'  ? cur <  lim2 : m2[2] === '<=' ? cur <= lim2 :
                   m2[2] === '>'  ? cur >  lim2 : cur >= lim2;
          }
          return true;
        }
        cur = dims[lhs];
        lim = lhs === 'aspect-ratio' ? mqRatio(rhs) : mqLen(rhs);
        if (lim === null) return null;
        return op === '<'  ? cur <  lim : op === '<=' ? cur <= lim :
               op === '>'  ? cur >  lim : op === '>=' ? cur >= lim :
               cur === lim;
      }
      m = /^([\w-]+)\s*(?::\s*([\s\S]+))?$/.exec(s.trim());
      if (!m) return null;
      name = m[1].toLowerCase();
      if (m[2] !== undefined) val = m[2].trim().toLowerCase();

      var w = global.innerWidth, h = global.innerHeight, n;
      switch (name) {
      case 'min-width':         n = mqLen(val);   return n === null ? null : w >= n;
      case 'max-width':         n = mqLen(val);   return n === null ? null : w <= n;
      case 'width':             if (val === null) return w > 0;
                                n = mqLen(val);   return n === null ? null : w === n;
      case 'min-height':        n = mqLen(val);   return n === null ? null : h >= n;
      case 'max-height':        n = mqLen(val);   return n === null ? null : h <= n;
      case 'height':            if (val === null) return h > 0;
                                n = mqLen(val);   return n === null ? null : h === n;
      case 'min-device-width':  n = mqLen(val);   return n === null ? null : w >= n;
      case 'max-device-width':  n = mqLen(val);   return n === null ? null : w <= n;
      case 'device-width':      if (val === null) return true;
                                n = mqLen(val);   return n === null ? null : w === n;
      case 'min-device-height': n = mqLen(val);   return n === null ? null : h >= n;
      case 'max-device-height': n = mqLen(val);   return n === null ? null : h <= n;
      case 'device-height':     if (val === null) return true;
                                n = mqLen(val);   return n === null ? null : h === n;
      case 'orientation':       return val === null ? true :
                                       val === (w >= h ? 'landscape' : 'portrait');
      case 'min-aspect-ratio':  n = mqRatio(val); return n === null ? null : w / h >= n;
      case 'max-aspect-ratio':  n = mqRatio(val); return n === null ? null : w / h <= n;
      case 'aspect-ratio':      if (val === null) return true;
                                n = mqRatio(val);
                                return n === null ? null : Math.abs(w / h - n) < 0.001;
      case 'min-resolution':    n = mqRes(val);   return n === null ? null : n <= 1;
      case 'max-resolution':    n = mqRes(val);   return n === null ? null : n >= 1;
      case 'resolution':        if (val === null) return true;
                                n = mqRes(val);   return n === null ? null : n === 1;
      case 'hover': case 'any-hover':
        return val === null ? true : val === 'hover';
      case 'pointer': case 'any-pointer':
        return val === null ? true : val === 'fine';
      case 'prefers-color-scheme':      return val === null || val === 'light';
      case 'prefers-reduced-motion':
      case 'prefers-reduced-transparency':
      case 'prefers-reduced-data':
      case 'prefers-contrast':
        return val === null ? false : val === 'no-preference';
      case 'forced-colors': case 'inverted-colors':
        return val === null ? false : val === 'none';
      case 'update':            return val === null || val === 'fast';
      case 'overflow-block': case 'overflow-inline':
        return val === null || val === 'scroll';
      case 'display-mode':      return val === null || val === 'browser';
      case 'scripting':         return val === null || val === 'enabled';
      case 'color':             return val === null ? true : mqLen(val) === 8;
      case 'min-color':         n = mqLen(val);   return n === null ? null : n <= 8;
      case 'max-color':         n = mqLen(val);   return n === null ? null : n >= 8;
      case 'color-gamut':       return val === null || val === 'srgb';
      case 'monochrome':        return val === null ? false : mqLen(val) === 0;
      case 'min-monochrome':    return mqLen(val) === 0;
      case 'grid':              return val === null ? false : mqLen(val) === 0;
      }
      return null;    /* unknown feature -> this query is `not all` */
    }
    /* condition: terms joined by and/or at paren depth 0; null poisons */
    function mqCond(s) {
      s = s.trim();
      var terms = [], ops = [], depth = 0, start = 0, i, tok;
      for (i = 0; i <= s.length; i++) {
        var c = i < s.length ? s.charAt(i) : '';
        if (c === '(') depth++;
        else if (c === ')') depth--;
        else if (depth === 0 &&
                 (i === s.length ||
                  (tok = /^(and|or)\s/.exec(s.slice(i).toLowerCase() + ' ')) &&
                  /[\s)]/.test(s.charAt(i - 1) || ' '))) {
          if (i === s.length) { terms.push(s.slice(start, i).trim()); break; }
          if (tok) {
            terms.push(s.slice(start, i).trim());
            ops.push(tok[1]);
            i += tok[1].length;
            start = i + 1;
          }
        }
      }
      var res = null;
      for (i = 0; i < terms.length; i++) {
        var t = terms[i], neg = false, v;
        if (t === '') continue;
        while (/^not\s/i.test(t)) { neg = !neg; t = t.replace(/^not\s+/i, ''); }
        if (t.charAt(0) === '(' && t.charAt(t.length - 1) === ')') {
          var inner = t.slice(1, -1).trim();
          v = (/^not\s/i.test(inner) || /\)\s*(and|or)\s|\s(and|or)\s*\(/i.test(inner) ||
               inner.charAt(0) === '(')
              ? mqCond(inner) : mqFeature(inner);
          if (v === null && !/[:<>=]/.test(inner)) v = mqCond(inner);
        } else {
          tok = t.toLowerCase();
          v = (tok === 'all' || tok === 'screen') ? true :
              (tok === 'print' || tok === 'speech' || tok === 'aural' ||
               tok === 'tty' || tok === 'tv' || tok === 'projection' ||
               tok === 'handheld' || tok === 'braille' || tok === 'embossed')
              ? false : mqFeature(t);
        }
        if (v === null) return null;
        if (neg) v = !v;
        res = i === 0 ? v : (ops[i - 1] === 'or' ? (res || v) : (res && v));
      }
      return res;
    }
    function mqMatches(query) {
      var parts = String(query).split(','), i;
      for (i = 0; i < parts.length; i++) {
        var q = parts[i].trim(), neg = false, r;
        if (q === '') continue;
        if (/^only\s/i.test(q)) q = q.replace(/^only\s+/i, '');
        else if (/^not\s/i.test(q)) { neg = true; q = q.replace(/^not\s+/i, ''); }
        r = mqCond(q);
        r = r === null ? false : neg ? !r : r;
        if (r) return true;
      }
      return false;
    }
    function mqRecheck() {
      var i, j;
      for (i = 0; i < mqLists.length; i++) {
        var l = mqLists[i], now = mqMatches(l.media);
        if (now === l._last) continue;
        l._last = now;
        var ev = mqEvent ?
            new mqEvent({ matches: now, media: l.media, target: l }) :
            { type: 'change', matches: now, media: l.media, target: l };
        try { if (typeof l.onchange === 'function') l.onchange(ev); } catch (e) { }
        for (j = 0; j < l._fns.length; j++) {
          try { l._fns[j].call(l, ev); } catch (e) { }
        }
      }
    }
    /* A real interface rather than an object literal: WebIDL puts the
     * operations on MediaQueryList.prototype and the name on the global, and
     * capability tests read it there -- `'MediaQueryList' in window` is how a
     * script asks whether this browser has media queries at all, and it
     * answered no while matchMedia() itself worked perfectly. */
    function MediaQueryList(media) {
      this.media = media;
      this.onchange = null;
      this._fns = [];
      this._last = mqMatches(media);
    }
    MediaQueryList.prototype = {
      constructor: MediaQueryList,
      addListener: function (fn) { if (fn) this._fns.push(fn); },
      removeListener: function (fn) {
        var k = this._fns.indexOf(fn);
        if (k >= 0) this._fns.splice(k, 1);
      },
      addEventListener: function (t, fn) {
        if (t === 'change' && fn) this._fns.push(fn);
      },
      removeEventListener: function (t, fn) {
        if (t === 'change') this.removeListener(fn);
      },
      dispatchEvent: function () { return false; }
    };
    try {
      Object.defineProperty(MediaQueryList.prototype, 'matches', {
        get: function () { return mqMatches(this.media); },
        configurable: true
      });
    } catch (e) { }
    def('MediaQueryList', MediaQueryList);

    /* What a change listener is handed. */
    function MediaQueryListEvent(init) {
      this.type = 'change';
      this.matches = init.matches;
      this.media = init.media;
      this.target = init.target;
    }
    def('MediaQueryListEvent', MediaQueryListEvent);
    mqEvent = MediaQueryListEvent;

    def('matchMedia', function (query) {
      var list = new MediaQueryList(String(query));
      mqLists.push(list);
      if (!mqResizeHooked && typeof global.addEventListener === 'function') {
        mqResizeHooked = true;
        global.addEventListener('resize', mqRecheck, false);
      }
      return list;
    });
  }
})
