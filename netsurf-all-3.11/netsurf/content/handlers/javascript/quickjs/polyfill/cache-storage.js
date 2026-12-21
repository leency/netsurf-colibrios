/* ---- CacheStorage (window.caches) ------------------------------------ *
 *
 * The Cache API as an in-memory store. Not a service-worker cache and not
 * persistent: entries live as long as the document does.
 *
 * That is enough because of what pages actually use it for. Telegram Web K
 * opens `caches.open(dbName)` as its media store and does so at module
 * scope, unguarded:
 *
 *     openDatabase() { return this.openDbPromise ??= caches.open(this.dbName) }
 *
 * With no `caches` that is a ReferenceError inside a module, which aborts
 * the whole module graph -- the client loaded its two hundred chunks and
 * then rendered nothing at all. A cold cache costs a re-download; a
 * missing one costs the application.
 *
 * Matching is by URL only. The spec's `ignoreSearch`/`ignoreVary` and
 * VARY-header negotiation are not modelled: everything here is same-origin
 * media keyed by a path the caller made up.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  if (global.caches === undefined && typeof global.Response === 'function') {
    /* Keys are page-supplied URLs, so they go in a prefixed slot rather
     * than straight onto an object -- "__proto__" is a legal cache key. */
    function cacheSlot(url) {
      return '#' + url;
    }

    function cacheKeyUrl(input) {
      if (input && typeof input.url === 'string') {	/* a Request */
        return input.url;
      }
      try {
        return new global.Request(String(input)).url;
      } catch (e) {
        return String(input);
      }
    }

    function cacheKeyRequest(input) {
      if (input && typeof input.url === 'string') {
        return input;
      }
      try {
        return new global.Request(String(input));
      } catch (e) {
        return { url: String(input), method: 'GET' };
      }
    }

    function CacheImpl(name) {
      this._name = String(name);
      this._order = [];		/* urls, in insertion order */
      this._entries = {};	/* slot -> { request, response } */
    }

    CacheImpl.prototype.match = function (request) {
      var entry = this._entries[cacheSlot(cacheKeyUrl(request))];

      return global.Promise.resolve(entry ? entry.response : undefined);
    };

    CacheImpl.prototype.matchAll = function (request) {
      var self = this;
      var out = [];
      var i, entry;

      if (request === undefined) {
        for (i = 0; i < this._order.length; i++) {
          out.push(this._entries[cacheSlot(this._order[i])].response);
        }
      } else {
        entry = self._entries[cacheSlot(cacheKeyUrl(request))];
        if (entry) {
          out.push(entry.response);
        }
      }
      return global.Promise.resolve(out);
    };

    CacheImpl.prototype.put = function (request, response) {
      var url = cacheKeyUrl(request);
      var slot = cacheSlot(url);

      if (!Object.prototype.hasOwnProperty.call(this._entries, slot)) {
        this._order.push(url);
      }
      this._entries[slot] = {
        request: cacheKeyRequest(request),
        response: response
      };
      return global.Promise.resolve();
    };

    CacheImpl.prototype.add = function (request) {
      var self = this;

      return global.fetch(request).then(function (response) {
        if (!response.ok) {
          throw new TypeError('Request failed');
        }
        return self.put(request, response);
      });
    };

    CacheImpl.prototype.addAll = function (requests) {
      var self = this;
      var jobs = [];
      var i;

      for (i = 0; i < requests.length; i++) {
        jobs.push(self.add(requests[i]));
      }
      return global.Promise.all(jobs).then(function () { });
    };

    CacheImpl.prototype['delete'] = function (request) {
      var url = cacheKeyUrl(request);
      var slot = cacheSlot(url);
      var i;

      if (!Object.prototype.hasOwnProperty.call(this._entries, slot)) {
        return global.Promise.resolve(false);
      }
      delete this._entries[slot];
      for (i = 0; i < this._order.length; i++) {
        if (this._order[i] === url) {
          this._order.splice(i, 1);
          break;
        }
      }
      return global.Promise.resolve(true);
    };

    CacheImpl.prototype.keys = function () {
      var out = [];
      var i;

      for (i = 0; i < this._order.length; i++) {
        out.push(this._entries[cacheSlot(this._order[i])].request);
      }
      return global.Promise.resolve(out);
    };

    function CacheStorageImpl() {
      this._names = [];
      this._caches = {};
    }

    CacheStorageImpl.prototype.open = function (name) {
      var slot = cacheSlot(String(name));

      if (!Object.prototype.hasOwnProperty.call(this._caches, slot)) {
        this._names.push(String(name));
        this._caches[slot] = new CacheImpl(name);
      }
      return global.Promise.resolve(this._caches[slot]);
    };

    CacheStorageImpl.prototype.has = function (name) {
      return global.Promise.resolve(
        Object.prototype.hasOwnProperty.call(this._caches,
                                             cacheSlot(String(name))));
    };

    CacheStorageImpl.prototype['delete'] = function (name) {
      var slot = cacheSlot(String(name));
      var i;

      if (!Object.prototype.hasOwnProperty.call(this._caches, slot)) {
        return global.Promise.resolve(false);
      }
      delete this._caches[slot];
      for (i = 0; i < this._names.length; i++) {
        if (this._names[i] === String(name)) {
          this._names.splice(i, 1);
          break;
        }
      }
      return global.Promise.resolve(true);
    };

    CacheStorageImpl.prototype.keys = function () {
      return global.Promise.resolve(this._names.slice());
    };

    /* Across every cache, in creation order, first hit wins -- as the spec
     * has it. Sequential rather than Promise.all because "first" here means
     * first by cache, not first to answer. */
    CacheStorageImpl.prototype.match = function (request) {
      var self = this;
      var i = 0;

      function step() {
        if (i >= self._names.length) {
          return global.Promise.resolve(undefined);
        }
        return self._caches[cacheSlot(self._names[i++])].match(request)
          .then(function (hit) {
            return hit === undefined ? step() : hit;
          });
      }

      return step();
    };

    def('Cache', CacheImpl);
    def('CacheStorage', CacheStorageImpl);
    def('caches', new CacheStorageImpl());
  }
})
