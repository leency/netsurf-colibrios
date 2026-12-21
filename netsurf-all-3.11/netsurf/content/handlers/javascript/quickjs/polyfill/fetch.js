/* ---- fetch --------------------------------------------------------- *
 * Built on XMLHttpRequest, which is the native binding. Everything
 * fetch() adds over XHR is promise plumbing and a Response wrapper, and
 * that is cheaper and easier to get right in JS than in C.
 *
 * Not provided, because XHR underneath cannot: streaming bodies,
 * redirect/cache/mode options. What is here is the shape bundles
 * actually use -- fetch(url, {signal}).then(r => r.json()).
 */
(function (global, nsk) {
  "use strict";
  var abortError = nsk.abortError, def = nsk.def, describe = nsk.describe,
      warn = nsk.warn;

  function parseHeaders(raw) {
    var map = {};
    var lines = String(raw || '').split(/\r?\n/);

    for (var i = 0; i < lines.length; i++) {
      var colon = lines[i].indexOf(':');
      if (colon > 0) {
        /* Header names are case-insensitive; normalise for lookup. */
        map[lines[i].substring(0, colon).toLowerCase().trim()] =
          lines[i].substring(colon + 1).trim();
      }
    }
    return map;
  }

  /* Headers has to be a real global constructor, not just the bag hanging
   * off a Response: bundles build request headers with `new Headers(...)`
   * BEFORE they ever call fetch(), so a missing constructor is a
   * ReferenceError that kills the whole call site. Gitea's repo file-tree
   * (loadChildren) is exactly that -- the left-hand folder list stayed
   * empty on git.kolibrios.org until this existed. */
  function Headers(init) {
    this._map = {};

    if (init === null || init === undefined) {
      return;
    }
    if (typeof init === 'string') {
      this._map = parseHeaders(init);
    } else if (typeof init.forEach === 'function') {
      /* Another Headers, or a Map. */
      init.forEach(function (v, k) { this.append(k, v); }, this);
    } else if (typeof init.length === 'number') {
      /* Array of [name, value] pairs. */
      for (var i = 0; i < init.length; i++) {
        this.append(init[i][0], init[i][1]);
      }
    } else {
      for (var k in init) {
        if (Object.prototype.hasOwnProperty.call(init, k)) {
          this.append(k, init[k]);
        }
      }
    }
  }
  Headers.prototype.get = function (name) {
    var key = String(name).toLowerCase();
    return Object.prototype.hasOwnProperty.call(this._map, key) ?
             this._map[key] : null;
  };
  Headers.prototype.has = function (name) {
    return Object.prototype.hasOwnProperty.call(this._map,
                                                String(name).toLowerCase());
  };
  Headers.prototype.set = function (name, value) {
    this._map[String(name).toLowerCase()] = String(value);
  };
  Headers.prototype.append = function (name, value) {
    var key = String(name).toLowerCase();
    /* Repeated names combine into one comma-separated value. */
    this._map[key] = Object.prototype.hasOwnProperty.call(this._map, key) ?
                       this._map[key] + ', ' + String(value) : String(value);
  };
  Headers.prototype['delete'] = function (name) {
    delete this._map[String(name).toLowerCase()];
  };
  Headers.prototype.forEach = function (cb, thisArg) {
    for (var k in this._map) {
      if (Object.prototype.hasOwnProperty.call(this._map, k)) {
        cb.call(thisArg, this._map[k], k, this);
      }
    }
  };
  /* Iterators, not arrays: tiktok.com's fetch wrapper drives
   * `headers.entries()` by hand -- `n = e.headers.entries(); while
   * ((t = n.next()) ...)` -- and an array has no next(), which threw
   * "Array.next is not a function" out of every response and left the
   * page white. Same shape as fdIterator (FormData) above: a snapshot
   * of the pairs in insertion order, iterable itself. */
  function headersIterator(h, pick) {
    var pairs = [];
    var index = 0;
    var iter;
    h.forEach(function (v, k) { pairs.push([k, v]); });
    iter = {
      next: function () {
        if (index < pairs.length) {
          return { value: pick(pairs[index++]), done: false };
        }
        return { value: undefined, done: true };
      }
    };
    if (typeof Symbol === 'function' && Symbol.iterator) {
      iter[Symbol.iterator] = function () { return iter; };
    }
    return iter;
  }
  Headers.prototype.keys = function () {
    return headersIterator(this, function (p) { return p[0]; });
  };
  Headers.prototype.values = function () {
    return headersIterator(this, function (p) { return p[1]; });
  };
  Headers.prototype.entries = function () {
    return headersIterator(this, function (p) { return [p[0], p[1]]; });
  };
  if (typeof Symbol === 'function' && Symbol.iterator) {
    Headers.prototype[Symbol.iterator] = Headers.prototype.entries;
  }

  function ResponseHeaders(raw) {
    Headers.call(this, String(raw || ''));
  }
  ResponseHeaders.prototype = Headers.prototype;

  function FetchResponse(xhr) {
    this.status = xhr.status;
    this.statusText = xhr.statusText || '';
    /* A file: or otherwise non-HTTP fetch reports no status; treat a
     * completed one as success rather than as a 0 failure. */
    this.ok = (xhr.status >= 200 && xhr.status < 300) || xhr.status === 0;
    this.url = xhr.responseURL || '';
    this.redirected = false;
    this.type = 'basic';
    this.headers = new ResponseHeaders(xhr.getAllResponseHeaders());
    /* Fetch says the body of a text response is a USVString, so text()
     * resolves with a string or the response has no body at all -- never
     * undefined.  It came back undefined for Google's CSS loader, whose
     *
     *     .then(d => d.text().then(e => { e.length && installCss(e) }))
     *
     * then died on `e.length` and took the page's stylesheet install with
     * it.  Honour the interface here; the warning says where the
     * non-string came from, since responseText itself is specified to be
     * a string too and something below is not keeping to it. */
    if (typeof xhr.responseText !== 'string') {
      warn('XHR responseText was ' + (typeof xhr.responseText) +
           ', not a string, for ' + this.url + ' (status ' +
           this.status + ')');
    }
    this._body = typeof xhr.responseText === 'string' ?
                   xhr.responseText : '';
    /* Kept for arrayBuffer(): the text body is a lossy view of a binary
     * response, so that path reads the raw bytes off the XHR instead
     * (xhr.nsRawResponseBuffer, see xhr.idl). */
    this._xhr = xhr;
    this.bodyUsed = false;
  }
  FetchResponse.prototype.text = function () {
    this.bodyUsed = true;
    var body = this._body;
    return new global.Promise(function (resolve) { resolve(body); });
  };
  FetchResponse.prototype.json = function () {
    this.bodyUsed = true;
    var body = this._body;
    return new global.Promise(function (resolve, reject) {
      try {
        resolve(JSON.parse(body));
      } catch (e) {
        reject(e);
      }
    });
  };
  /* Binary body. A fetched response reads the bytes the fetcher actually
   * received; a hand-built `new Response(string)` has only its string, so
   * that falls back to a char-code copy (Latin-1, as Response(String) is
   * anyway not a way to carry binary data). */
  FetchResponse.prototype.arrayBuffer = function () {
    this.bodyUsed = true;
    var xhr = this._xhr;
    var body = this._body;
    return new global.Promise(function (resolve) {
      var buf, view, i;

      if (xhr !== undefined && xhr !== null) {
        buf = xhr.nsRawResponseBuffer;
        if (buf) {
          resolve(buf);
          return;
        }
      }
      view = new Uint8Array(body.length);
      for (i = 0; i < body.length; i++) {
        view[i] = body.charCodeAt(i) & 0xff;
      }
      resolve(view.buffer);
    });
  };
  /* The body as a Blob. Absent entirely until the Cache API arrived below:
   * storing a Response and reading it back with .blob() is how Telegram Web
   * K keeps downloaded media, and `resp.blob is not a function` ended that
   * as surely as a missing `caches` did.
   *
   * Blob in this port is a string wrapper (see BlobImpl), so this is the
   * text view for a hand-built Response and the raw bytes, latin-1 folded,
   * for a fetched one -- the same distinction arrayBuffer() already makes. */
  FetchResponse.prototype.blob = function () {
    var self = this;

    this.bodyUsed = true;
    return new global.Promise(function (resolve) {
      var type = '';
      var bytes, text, i;

      try {
        type = self.headers.get('content-type') || '';
      } catch (e) { }

      if (self._xhr !== undefined && self._xhr !== null) {
        /* Chunked, not one character at a time: a worker bundle arrives
         * here as 1.5 MB, and the per-byte form costs 14x as much. */
        bytes = fetchResponseBytes(self);
        text = latin1FromBytes(bytes);
      } else {
        text = self._body;
      }
      resolve(new global.Blob([text], { type: type }));
    });
  };

  FetchResponse.prototype.clone = function () {
    return this;
  };

  /* What `new Response(x)` keeps as its body.
   *
   * String(x) alone turned a Blob into "[object Blob]" and a typed array
   * into a comma-joined list of numbers -- silently, so a Response built
   * around binary data read back as a plausible-looking string. Blob is a
   * string wrapper here, and a buffer folds to latin-1, which is the same
   * representation arrayBuffer() and blob() read back out. */
  /* Bytes as a latin-1 string, in chunks. apply() has an argument-count
   * limit, so the chunk is small enough to stay well inside it. */
  function latin1FromBytes(view) {
    var parts = [];
    var i;

    for (i = 0; i < view.length; i += 8192) {
      parts.push(String.fromCharCode.apply(
        null, view.subarray ? view.subarray(i, i + 8192)
                            : Array.prototype.slice.call(view, i, i + 8192)));
    }
    return parts.join('');
  }

  function nsResponseBodyText(body) {
    var view, text, i;

    if (body === undefined || body === null) {
      return '';
    }
    if (typeof body === 'string') {
      return body;
    }
    if (typeof body._blobText === 'string') {	/* a Blob */
      return body._blobText;
    }
    view = null;
    if (typeof ArrayBuffer === 'function') {
      if (body instanceof ArrayBuffer) {
        view = new Uint8Array(body);
      } else if (typeof ArrayBuffer.isView === 'function' &&
                 ArrayBuffer.isView(body) && body.buffer) {
        view = new Uint8Array(body.buffer, body.byteOffset, body.byteLength);
      }
    }
    if (view === null) {
      return String(body);
    }
    return latin1FromBytes(view);
  }

  /* The response body as bytes, exactly as they came off the wire.
   *
   * Not charCodeAt over _body: that is the text view, and every character
   * above 0x7f in it is already a decoded code point, so re-encoding it
   * byte-wise would mangle any non-ASCII payload. nsRawResponseBuffer is
   * the fetcher's own buffer (see xhr.idl); the char-code path is only for
   * a hand-built `new Response(string)`, which is not a way to carry binary
   * data anyway.
   */
  function fetchResponseBytes(resp) {
    var xhr = resp._xhr;
    var body, view, buf, i;

    if (xhr !== undefined && xhr !== null) {
      buf = xhr.nsRawResponseBuffer;
      if (buf) {
        return new Uint8Array(buf);
      }
    }

    body = resp._body || '';
    view = new Uint8Array(body.length);
    for (i = 0; i < body.length; i++) {
      view[i] = body.charCodeAt(i) & 0xff;
    }
    return view;
  }

  /* response.body -- a ReadableStream over those bytes.
   *
   * Its absence was not a missing nicety, it was silent data loss. Angular's
   * FetchBackend reads a response ONLY through this stream:
   *
   *     if (res.body) { reader = res.body.getReader(); ... body = parse(...) }
   *     ...
   *     ok ? observer.next(new HttpResponse({body, status, ...}))
   *
   * With no `body` the whole read is skipped, `body` stays null, and the
   * request still completes 200 OK -- so every JSON API on the page answers
   * null and nothing anywhere reports an error. On rozetka.com.ua that made
   * zod reject all three of its resources with "Expected object, received
   * null" at the root, which is what left the goods sections empty.
   *
   * Memoised: `res.body` is read repeatedly (Angular reads it twice before
   * taking a reader), and a fresh stream each time would hand out a second
   * reader over an already-drained body. Lazily built, because most
   * responses are consumed with .json()/.text() and never touch this. */
  try {
    Object.defineProperty(FetchResponse.prototype, 'body', {
      configurable: true,
      get: function () {
        if (this._bodyStream !== undefined) {
          return this._bodyStream;
        }
        if (typeof global.ReadableStream !== 'function') {
          this._bodyStream = null;
          return null;
        }

        var bytes = fetchResponseBytes(this);

        this._bodyStream = new global.ReadableStream({
          start: function (c) {
            /* One chunk: the whole response is already in memory, so
             * there is nothing to stream in pieces. A zero-length body
             * enqueues nothing and closes, which readers see as an
             * immediate done -- the same as a real empty body. */
            if (bytes.length > 0) {
              c.enqueue(bytes);
            }
            c.close();
          }
        });
        return this._bodyStream;
      }
    });
  } catch (e) {
    warn('fetch: could not install Response.body (' + describe(e) + ')');
  }

  /* Response/Request as constructible globals. Same reasoning as Headers:
   * code feature-detects and constructs these before any network call. */
  function Response(body, init) {
    var opts = init || {};

    this.status = opts.status === undefined ? 200 : opts.status;
    this.statusText = opts.statusText || '';
    this.ok = this.status >= 200 && this.status < 300;
    this.url = opts.url || '';
    this.redirected = false;
    this.type = 'default';
    this.headers = opts.headers instanceof Headers ?
                     opts.headers : new Headers(opts.headers);
    this._body = nsResponseBodyText(body);
    this.bodyUsed = false;
  }
  Response.prototype = FetchResponse.prototype;

  /* Request's IDL attributes are readonly accessors on Request.prototype;
   * these used to be written straight onto the instance.
   *
   * That is not pedantry. A library that has to observe every request takes
   * the interface's own getter once, at load, and calls it with whatever
   * object it is later handed:
   *
   *     const get = Object.getOwnPropertyDescriptor(Request.prototype,
   *                                                 "url").get;
   *
   * -- transcend-cdn's airgap.js, the consent bundle on vimeo.com. With the
   * values on the instance there is no descriptor to take, and `.get` on
   * undefined threw before the bundle had done anything.
   *
   * A browser's `Object.keys(new Request('/x'))` is `[]`, so the values go in
   * one non-enumerable slot and the accessors read it back. Readonly, as in a
   * browser: assigning to req.url is a no-op here and throws in strict mode
   * there, which is the same answer.
   */
  var REQ_SLOT = '_nsRequestState';
  var REQ_ATTRS = ['url', 'method', 'headers', 'body', 'credentials', 'mode',
                   'signal', 'cache', 'redirect', 'referrer',
                   'referrerPolicy', 'integrity', 'keepalive', 'destination',
                   'bodyUsed'];

  function Request(input, init) {
    var opts = init || {};
    /* Only a Request carries method/headers/body to copy. Every OTHER
     * first argument -- a string, and notably a URL object -- is just
     * stringified, which is what runs URL.prototype.toString.
     *
     * Testing `typeof input === 'object'` instead took a URL down this
     * path, and `String(url.url)` is the string "undefined": seznam.cz's
     * cwl.js does `fetch(new URL(...))` for its consent configuration, so
     * the request went to https://www.seznam.cz/undefined, came back 404
     * with the homepage, and CMP init failed. */
    var from = (input && typeof input === 'object' &&
                typeof input.url === 'string') ? input : null;
    var state = {
      url: from ? from.url : String(input),
      method: String(opts.method || (from && from.method) || 'GET'),
      headers: new Headers(opts.headers || (from && from.headers)),
      body: opts.body !== undefined ? opts.body : (from && from.body),
      credentials: opts.credentials ||
                   (from && from.credentials) || 'same-origin',
      mode: opts.mode || (from && from.mode) || 'cors',
      signal: opts.signal !== undefined ? opts.signal :
                (from && from.signal) || null,
      /* Declared but not acted on: the request goes out through XHR, which
       * behaves as each of these defaults describes anyway. Carrying what
       * was asked for is still worth it -- a caller reads back what it
       * passed, and `'cache' in Request.prototype` answers correctly. */
      cache: opts.cache || (from && from.cache) || 'default',
      redirect: opts.redirect || (from && from.redirect) || 'follow',
      referrer: opts.referrer !== undefined ? String(opts.referrer) :
                  ((from && from.referrer) || 'about:client'),
      referrerPolicy: opts.referrerPolicy ||
                      (from && from.referrerPolicy) || '',
      integrity: opts.integrity || (from && from.integrity) || '',
      keepalive: !!(opts.keepalive !== undefined ? opts.keepalive :
                    (from && from.keepalive)),
      destination: '',
      bodyUsed: false
    };

    try {
      Object.defineProperty(this, REQ_SLOT, {
        value: state, writable: true, configurable: true
      });
    } catch (e) {
      this[REQ_SLOT] = state;
    }
  }

  try {
    (function () {
      function defineReqAttr(name) {
        Object.defineProperty(Request.prototype, name, {
          get: function () {
            var state = this[REQ_SLOT];

            if (!state) {
              throw new TypeError(
                'Request.prototype.' + name + ' called on a non-Request');
            }
            return state[name];
          },
          enumerable: true,
          configurable: true
        });
      }
      var i;

      for (i = 0; i < REQ_ATTRS.length; i++) {
        defineReqAttr(REQ_ATTRS[i]);
      }
    }());
  } catch (e) {
    warn('fetch: could not install Request attributes (' + describe(e) + ')');
  }

  Request.prototype.clone = function () {
    return new Request(this);
  };

  /* ---- Request's half of the Body mixin ---------------------------------
   *
   * Response has had text()/json()/arrayBuffer()/blob() all along; Request
   * had none of them, and it needs the same set. A Request is not only a
   * thing you send: middleware reads the body back out of one it was handed
   * (`const payload = await request.json()` in a fetch wrapper, a service
   * worker shim, an offline queue that stores `await req.blob()`), and it
   * reads it unguarded. `Request.blob is not a function` and
   * `Request.json is not a function` came out of exactly those wrappers,
   * 13 times over the sweep.
   *
   * Everything funnels through one resolution to a byte string -- one char
   * per byte -- because that is the representation Blob uses in this port
   * and the only one that survives binary bodies. A ReadableStream body is
   * drained through nsDrainBody(), the same way send() drains it.
   */
  function nsRequestBodyText(body) {
    return nsDrainBody(body).then(function (b) {
      /* FormData has no wire form of its own here -- the native send()
       * builds the multipart envelope -- and String(fd) is the useless
       * "[object FormData]", so say empty rather than lie. Everything
       * else (string, Blob, ArrayBuffer/view, URLSearchParams through
       * its toString) is what Response bodies already resolve to. */
      if (b !== null && b !== undefined && typeof b === 'object' &&
          typeof global.FormData === 'function' &&
          b instanceof global.FormData) {
        return '';
      }
      return nsResponseBodyText(b);
    });
  }

  (function () {
    function bodyOf(self, who) {
      var state = self[REQ_SLOT];

      if (!state) {
        throw new TypeError(
          'Request.prototype.' + who + ' called on a non-Request');
      }
      state.bodyUsed = true;
      return state.body;
    }

    Request.prototype.text = function () {
      return nsRequestBodyText(bodyOf(this, 'text'));
    };
    Request.prototype.json = function () {
      return nsRequestBodyText(bodyOf(this, 'json')).then(function (t) {
        return JSON.parse(t);
      });
    };
    Request.prototype.arrayBuffer = function () {
      return nsRequestBodyText(bodyOf(this, 'arrayBuffer'))
        .then(function (t) {
          var view = new Uint8Array(t.length);
          var i;

          for (i = 0; i < t.length; i++) {
            view[i] = t.charCodeAt(i) & 0xff;
          }
          return view.buffer;
        });
    };
    Request.prototype.blob = function () {
      var self = this;

      return nsRequestBodyText(bodyOf(this, 'blob')).then(function (t) {
        var type = '';

        try {
          type = self.headers.get('content-type') || '';
        } catch (e) { }
        return new global.Blob([t], { type: type });
      });
    };
    Request.prototype.formData = function () {
      var body = bodyOf(this, 'formData');

      /* Only the urlencoded form can be reconstructed: a multipart body
       * is assembled natively at send() time and never exists as text
       * here. Returning an empty FormData beats throwing -- the callers
       * that reach for this are logging and replay wrappers. */
      return nsRequestBodyText(body).then(function (t) {
        var fd = new global.FormData();
        var pairs, i, eq, k, v;

        if (t !== '') {
          pairs = t.split('&');
          for (i = 0; i < pairs.length; i++) {
            if (pairs[i] === '') {
              continue;
            }
            eq = pairs[i].indexOf('=');
            k = eq < 0 ? pairs[i] : pairs[i].substring(0, eq);
            v = eq < 0 ? '' : pairs[i].substring(eq + 1);
            try {
              fd.append(decodeURIComponent(k.replace(/\+/g, ' ')),
                        decodeURIComponent(v.replace(/\+/g, ' ')));
            } catch (e) {
              fd.append(k, v);
            }
          }
        }
        return fd;
      });
    };
  }());

  if (typeof global.Headers !== 'function') {
    def('Headers', Headers);
  }
  if (typeof global.Response !== 'function') {
    def('Response', Response);
  }
  if (typeof global.Request !== 'function') {
    def('Request', Request);
  }

  if (typeof global.fetch !== 'function' &&
      typeof global.XMLHttpRequest === 'function') {
    def('fetch', function (input, init) {
      /* Normalising through Request means a Request first argument carries
       * its method/headers/body across, which the plain opts-only form
       * silently dropped. */
      var req = new Request(input, init);
      var signal = req.signal;

      return new global.Promise(function (resolve, reject) {
        var xhr = new global.XMLHttpRequest();
        var url = req.url;
        var onAbort;

        /* An already-aborted signal never sends the request at all. */
        if (signal && signal.aborted) {
          reject(signal.reason !== undefined ? signal.reason : abortError());
          return;
        }

        xhr.open(req.method, url);

        req.headers.forEach(function (v, k) {
          xhr.setRequestHeader(k, v);
        });
        if (req.credentials === 'include') {
          xhr.withCredentials = true;
        }

        if (signal && typeof signal.addEventListener === 'function') {
          onAbort = function () {
            try {
              xhr.abort();
            } catch (e) { }
          };
          signal.addEventListener('abort', onAbort);
        }

        xhr.onload = function () { resolve(new FetchResponse(xhr)); };
        /* Per spec a fetch rejects only on network failure, never on an
         * HTTP error status -- that is what response.ok is for. */
        xhr.onerror = function () {
          reject(new TypeError('Network request failed'));
        };
        xhr.ontimeout = function () {
          reject(new TypeError('Network request timed out'));
        };
        /* A signalled abort rejects with the signal's reason (an
         * AbortError by default), which is what callers filter on to tell
         * "I cancelled this" apart from "the network died". */
        xhr.onabort = function () {
          if (signal && signal.aborted) {
            reject(signal.reason !== undefined ? signal.reason : abortError());
          } else {
            reject(new TypeError('Network request aborted'));
          }
        };

        /* A ReadableStream body has to be drained before it can be sent:
         * XHR takes bytes, not a source, and the stream's chunks only
         * arrive through its reader. Everything else goes straight out.
         *
         * youtube posts its /youtubei/v1/* protobufs this way; before this
         * the stream object reached the native send() and was stringified
         * to "[object Object]", so the player and browse endpoints answered
         * a few hundred bytes of error and the feed stayed empty. */
        nsDrainBody(req.body).then(function (sendable) {
          try {
            xhr.send(sendable);
          } catch (e) {
            reject(e);
          }
        }, function (e) {
          reject(e);
        });
      });
    });
  }

  /* A stream chunk as a Uint8Array, or null when it is not binary. */
  function nsChunkBytes(v) {
    if (v === null || v === undefined || typeof v !== 'object' ||
        typeof ArrayBuffer !== 'function') {
      return null;
    }
    if (v instanceof ArrayBuffer) {
      return new Uint8Array(v);
    }
    if (typeof ArrayBuffer.isView === 'function' && ArrayBuffer.isView(v) &&
        v.buffer) {
      return new Uint8Array(v.buffer, v.byteOffset, v.byteLength);
    }
    return null;
  }

  /* Resolve a request body to something xhr.send() understands: a
   * ReadableStream is read to the end and concatenated, anything else is
   * passed through untouched. */
  function nsDrainBody(body) {
    if (body === null || body === undefined || typeof body !== 'object' ||
        typeof body.getReader !== 'function') {
      return Promise.resolve(body);
    }

    return new Promise(function (resolve, reject) {
      var reader = body.getReader();
      var chunks = [], total = 0;

      function step() {
        reader.read().then(function (r) {
          var i, out, at;

          if (!r.done) {
            var c = nsChunkBytes(r.value);

            if (c === null && typeof r.value === 'string') {
              /* A string chunk: UTF-8 it the same way a real stream body
               * would be encoded. */
              c = new TextEncoder().encode(r.value);
            }
            if (c !== null && c !== undefined) {
              chunks.push(c);
              total += c.length;
            }
            step();
            return;
          }

          out = new Uint8Array(total);
          for (i = 0, at = 0; i < chunks.length; i++) {
            out.set(chunks[i], at);
            at += chunks[i].length;
          }
          resolve(out);
        }, reject);
      }

      step();
    });
  }
})
