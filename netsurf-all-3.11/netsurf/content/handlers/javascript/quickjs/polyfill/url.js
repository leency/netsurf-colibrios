/* ---- URLSearchParams / URL --------------------------------------- *
 * The generated Window bindings publish these names, but only as stubs
 * whose constructor throws "Bad constructor" -- the IDL is present and
 * the implementation is not.  A throwing constructor is worse than an
 * absent global for a bundled script: the exception escapes to the top
 * level and the entire file is abandoned.  Both are cheap to provide
 * for real, so provide them. */

/* application/x-www-form-urlencoded.  encodeURIComponent() is close but
 * leaves !'()~ alone and encodes space as %20. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  function formEncode(str) {
    return encodeURIComponent(String(str))
      .replace(/[!'()~]/g, function (c) {
        return '%' + c.charCodeAt(0).toString(16).toUpperCase();
      })
      .replace(/%20/g, '+');
  }

  function formDecode(str) {
    try {
      return decodeURIComponent(String(str).replace(/\+/g, ' '));
    } catch (e) {
      /* A stray % is not an error here, unlike in decodeURIComponent. */
      return String(str).replace(/\+/g, ' ');
    }
  }

  function USP(init) {
    /* pairs is the whole state: order is observable and duplicate names
     * are legal, so a plain object would not do. */
    this._pairs = [];

    if (init === undefined || init === null || init === '') {
      return;
    }
    if (typeof init === 'string') {
      var text = init.charAt(0) === '?' ? init.substring(1) : init;
      var parts = text.split('&');
      for (var i = 0; i < parts.length; i++) {
        if (parts[i] === '') {
          continue;
        }
        var eq = parts[i].indexOf('=');
        if (eq < 0) {
          this._pairs.push([formDecode(parts[i]), '']);
        } else {
          this._pairs.push([formDecode(parts[i].substring(0, eq)),
                            formDecode(parts[i].substring(eq + 1))]);
        }
      }
      return;
    }
    if (init instanceof USP) {
      for (var j = 0; j < init._pairs.length; j++) {
        this._pairs.push([init._pairs[j][0], init._pairs[j][1]]);
      }
      return;
    }
    if (typeof init.length === 'number') {	/* sequence of pairs */
      for (var k = 0; k < init.length; k++) {
        this._pairs.push([String(init[k][0]), String(init[k][1])]);
      }
      return;
    }
    for (var name in init) {			/* record */
      if (Object.prototype.hasOwnProperty.call(init, name)) {
        this._pairs.push([name, String(init[name])]);
      }
    }
  }

  USP.prototype.append = function (name, value) {
    this._pairs.push([String(name), String(value)]);
  };

  USP.prototype.get = function (name) {
    name = String(name);
    for (var i = 0; i < this._pairs.length; i++) {
      if (this._pairs[i][0] === name) {
        return this._pairs[i][1];
      }
    }
    return null;
  };

  USP.prototype.getAll = function (name) {
    name = String(name);
    var out = [];
    for (var i = 0; i < this._pairs.length; i++) {
      if (this._pairs[i][0] === name) {
        out.push(this._pairs[i][1]);
      }
    }
    return out;
  };

  USP.prototype.has = function (name) {
    return this.get(String(name)) !== null;
  };

  /* Compacted in place, and nothing written at all when the name is not
   * there. The old version built a second array of pairs on EVERY call,
   * match or no match, and olx.ua made this the single hottest JS frame
   * on the page: 76 of 333 samples in one scroll window -- 23% of all
   * script time spent scrolling -- against a query string of a handful
   * of parameters. The cost was never the scan, it was the garbage. */
  /* How often the page asks, so the next profile can say whether the
   * remaining cost is the call count or the work per call. Logged at a
   * few milestones only, never per call. */
  var uspDelN = 0;

  USP.prototype['delete'] = function (name) {
    name = String(name);

    uspDelN++;
    if (uspDelN === 1000 || uspDelN === 5000 || uspDelN === 20000 ||
        uspDelN === 50000 || uspDelN === 100000) {
      try {
        console.log('USPDEL n=' + uspDelN +
                    ' pairs=' + this._pairs.length);
      } catch (e) { }
    }

    var pairs = this._pairs;
    var n = pairs.length;
    var w = 0;
    var i;

    for (i = 0; i < n; i++) {
      if (pairs[i][0] !== name) {
        if (w !== i) {
          pairs[w] = pairs[i];
        }
        w++;
      }
    }
    if (w !== n) {
      pairs.length = w;
    }
  };

  /* set() replaces the first match in place and drops the rest, which is
   * what keeps parameter order stable across a set(). */
  USP.prototype.set = function (name, value) {
    name = String(name);
    value = String(value);

    var pairs = this._pairs;
    var n = pairs.length;
    var w = 0;
    var done = false;
    var i;

    for (i = 0; i < n; i++) {
      if (pairs[i][0] !== name) {
        if (w !== i) {
          pairs[w] = pairs[i];
        }
        w++;
      } else if (!done) {
        pairs[w] = [name, value];
        w++;
        done = true;
      }
    }
    if (w !== n) {
      pairs.length = w;
    }
    if (!done) {
      pairs.push([name, value]);
    }
  };

  USP.prototype.sort = function () {
    this._pairs.sort(function (a, b) {
      return a[0] < b[0] ? -1 : (a[0] > b[0] ? 1 : 0);
    });
  };

  USP.prototype.forEach = function (cb, thisArg) {
    for (var i = 0; i < this._pairs.length; i++) {
      cb.call(thisArg, this._pairs[i][1], this._pairs[i][0], this);
    }
  };

  USP.prototype.toString = function () {
    var out = [];
    for (var i = 0; i < this._pairs.length; i++) {
      out.push(formEncode(this._pairs[i][0]) + '=' +
               formEncode(this._pairs[i][1]));
    }
    return out.join('&');
  };

  function uspIterator(params, pick) {
    var index = 0;
    var iter = {
      next: function () {
        if (index < params._pairs.length) {
          return { value: pick(params._pairs[index++]), done: false };
        }
        return { value: undefined, done: true };
      }
    };
    if (typeof Symbol === 'function' && Symbol.iterator) {
      iter[Symbol.iterator] = function () { return iter; };
    }
    return iter;
  }

  USP.prototype.keys = function () {
    return uspIterator(this, function (p) { return p[0]; });
  };
  USP.prototype.values = function () {
    return uspIterator(this, function (p) { return p[1]; });
  };
  USP.prototype.entries = function () {
    return uspIterator(this, function (p) { return [p[0], p[1]]; });
  };
  if (typeof Symbol === 'function' && Symbol.iterator) {
    USP.prototype[Symbol.iterator] = USP.prototype.entries;
  }

  /* `.size` (URL Standard, 2023). An ACCESSOR on the prototype, not a data
   * property on the instance: the wrapping idiom is
   * Object.getOwnPropertyDescriptor(URLSearchParams.prototype, 'size')
   * followed by d.get.call(params), and a per-instance value answers the
   * first half with null. tests/idldesc.html holds the list. */
  try {
    Object.defineProperty(USP.prototype, 'size', {
      configurable: true,
      get: function () {
        return this && this._pairs ? this._pairs.length : 0;
      }
    });
  } catch (ignored) {
    /* an engine that will not take an accessor here still gets the rest */
  }

  def('URLSearchParams', USP);

  /* RFC 3986 relative-reference resolution.  Enough of it to resolve the
   * forms pages actually use; userinfo is carried along untouched. */
  var URL_RE =
    /^([a-zA-Z][a-zA-Z0-9+.\-]*:)(\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#[\s\S]*)?$/;
  var URL_REL_RE = /^(\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#[\s\S]*)?$/;

  function removeDotSegments(path) {
    var segments = path.split('/');
    var out = [];
    for (var i = 0; i < segments.length; i++) {
      var seg = segments[i];
      if (seg === '.') {
        if (i === segments.length - 1) {
          out.push('');
        }
      } else if (seg === '..') {
        if (out.length > 1) {
          out.pop();
        }
        if (i === segments.length - 1) {
          out.push('');
        }
      } else {
        out.push(seg);
      }
    }
    return out.join('/');
  }

  function splitURL(input) {
    var m = URL_RE.exec(input);
    if (!m) {
      return null;
    }
    return {
      scheme: m[1].toLowerCase(),
      authority: m[2] === undefined ? null : (m[3] || ''),
      path: m[4] || '',
      query: m[5] || '',
      hash: m[6] || ''
    };
  }

  function resolveURL(input, base) {
    var abs = splitURL(input);
    if (abs) {
      if (abs.authority !== null) {
        abs.path = removeDotSegments(abs.path);
      }
      return abs;
    }
    if (!base) {
      return null;
    }

    var m = URL_REL_RE.exec(input);
    if (!m) {
      return null;
    }
    /* URL_REL_RE has no scheme group, so it is numbered one lower. */
    var authority = m[1] === undefined ? null : (m[2] || '');
    var path = m[3] || '';
    var query = m[4] || '';
    var hash = m[5] || '';

    if (authority !== null) {			/* //host/path */
      return { scheme: base.scheme, authority: authority,
               path: removeDotSegments(path), query: query, hash: hash };
    }
    if (path === '') {				/* ?q or #f alone */
      return { scheme: base.scheme, authority: base.authority,
               path: base.path,
               query: query === '' ? base.query : query, hash: hash };
    }
    if (path.charAt(0) !== '/') {		/* merge with base path */
      var cut = base.path.lastIndexOf('/');
      var prefix = (base.authority !== null && base.path === '') ? '/' :
                   (cut < 0 ? '' : base.path.substring(0, cut + 1));
      path = prefix + path;
    }
    return { scheme: base.scheme, authority: base.authority,
             path: removeDotSegments(path), query: query, hash: hash };
  }

  function splitAuthority(authority) {
    var host = authority === null ? '' : authority;
    var at = host.lastIndexOf('@');
    var userinfo = '';

    if (at >= 0) {
      userinfo = host.substring(0, at);
      host = host.substring(at + 1);
    }

    var port = '';
    /* Only a colon outside [] delimits a port, so IPv6 literals survive. */
    var colon = host.lastIndexOf(':');
    if (colon >= 0 && host.indexOf(']', colon) < 0) {
      port = host.substring(colon + 1);
      host = host.substring(0, colon);
    }
    return { userinfo: userinfo, hostname: host.toLowerCase(), port: port };
  }

  var DEFAULT_PORT = { 'http:': '80', 'https:': '443', 'ws:': '80',
                       'wss:': '443', 'ftp:': '21' };

  function URLImpl(url, base) {
    var baseParts = null;

    if (base !== undefined && base !== null) {
      baseParts = splitURL(String(base));
      if (baseParts === null) {
        throw new TypeError('Invalid base URL');
      }
      if (baseParts.authority !== null) {
        baseParts.path = removeDotSegments(baseParts.path);
      }
    }

    var parts = resolveURL(String(url), baseParts);
    if (parts === null) {
      throw new TypeError('Invalid URL');
    }

    var auth = splitAuthority(parts.authority);
    if (auth.port === DEFAULT_PORT[parts.scheme]) {
      auth.port = '';
    }

    this._scheme = parts.scheme;
    this._hasAuthority = parts.authority !== null;
    this._userinfo = auth.userinfo;
    this._hostname = auth.hostname;
    this._port = auth.port;
    this._path = parts.path;
    this._hash = parts.hash;
    this._params = new USP(parts.query);
  }

  function urlProp(name, get, set) {
    var descriptor = { configurable: true, enumerable: true, get: get };
    if (set) {
      descriptor.set = set;
    }
    Object.defineProperty(URLImpl.prototype, name, descriptor);
  }

  urlProp('protocol', function () { return this._scheme; },
          function (v) {
            v = String(v);
            this._scheme = (v.charAt(v.length - 1) === ':' ? v : v + ':')
                             .toLowerCase();
          });
  urlProp('hostname', function () { return this._hostname; },
          function (v) { this._hostname = String(v).toLowerCase(); });
  urlProp('port', function () { return this._port; },
          function (v) { this._port = v === '' ? '' : String(v); });
  urlProp('host', function () {
            return this._port === '' ? this._hostname :
                   this._hostname + ':' + this._port;
          },
          function (v) {
            var split = splitAuthority(String(v));
            this._hostname = split.hostname;
            this._port = split.port;
          });
  urlProp('origin', function () {
    return this._hasAuthority ? this._scheme + '//' + this.host : 'null';
  });
  urlProp('pathname', function () { return this._path; },
          function (v) {
            v = String(v);
            this._path = (this._hasAuthority && v.charAt(0) !== '/') ?
                           '/' + v : v;
          });
  urlProp('search', function () {
            var query = this._params.toString();
            return query === '' ? '' : '?' + query;
          },
          function (v) { this._params = new USP(String(v)); });
  urlProp('hash', function () { return this._hash; },
          function (v) {
            v = String(v);
            this._hash = (v === '' || v === '#') ? '' :
                         (v.charAt(0) === '#' ? v : '#' + v);
          });
  /* Live, as in the real interface: mutating it changes the URL's search. */
  urlProp('searchParams', function () { return this._params; });
  urlProp('href', function () {
            var out = this._scheme;
            if (this._hasAuthority) {
              out += '//';
              if (this._userinfo !== '') {
                out += this._userinfo + '@';
              }
              out += this.host;
            }
            return out + this._path + this.search + this._hash;
          },
          function (v) { URLImpl.call(this, String(v)); });

  URLImpl.prototype.toString = function () { return this.href; };
  URLImpl.prototype.toJSON = function () { return this.href; };

  /* URL.canParse(url[, base]) -- "would `new URL(...)` throw?", without the
   * throw. It is the modern replacement for the try/catch idiom and the
   * shape feature detection takes, so code that reaches for it reaches for
   * it unguarded: `URL.canParse is not a function` is a TypeError, not a
   * falsy answer, and takes the caller down with it. */
  URLImpl.canParse = function (url, base) {
    try {
      /* eslint-disable-next-line no-new */
      new URLImpl(url, base);
      return true;
    } catch (ignored) {
      return false;
    }
  };
  URLImpl.parse = function (url, base) {
    try {
      return new URLImpl(url, base);
    } catch (ignored) {
      return null;
    }
  };

  return { URLImpl: URLImpl, formEncode: formEncode };
})
