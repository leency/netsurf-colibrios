/* ---- IndexedDB --------------------------------------------------
 *
 * A real implementation of the API, on top of localStorage.
 *
 * The reason it exists is the same one the rest of this file exists for:
 * `indexedDB` is not an optional nicety a page degrades past. Bundles read
 * it at module scope, offline caches and analytics queues open a database
 * before rendering anything, and workbox-style code paths reference
 * `IDBKeyRange` in a comparison. A missing global is a ReferenceError that
 * kills the script and everything registered after it.
 *
 * What is implemented: IDBFactory (open/deleteDatabase/cmp/databases),
 * IDBOpenDBRequest with versionchange upgrades, IDBDatabase, IDBTransaction
 * with commit/abort semantics, IDBObjectStore, IDBIndex (including unique
 * and multiEntry), IDBCursor and IDBCursorWithValue, IDBKeyRange, the
 * spec's key type ordering and key path extraction, and the asynchronous
 * request model -- results are delivered from a queued task, so the
 * universal `req = store.get(k); req.onsuccess = ...` ordering works.
 *
 * Where it departs from the spec, and why:
 *
 *   - Storage is one localStorage entry per database, rewritten when a
 *     read-write transaction commits. That is a 5 MB ceiling, which is the
 *     honest trade for having any persistence at all on this port; a page
 *     storing more than that gets a QuotaExceededError rather than silent
 *     loss. The rewrite is not O(db) work in script, though: each record
 *     keeps the text it was serialised to, so a commit encodes only what
 *     changed and joins the rest (see IdbRecord).
 *   - Values are cloned with a structured-clone approximation that keeps
 *     Date and plain objects/arrays and rejects functions with
 *     DataCloneError. Blob, File, Map, Set and typed arrays are not
 *     preserved -- there is no Blob here at all -- and a value containing
 *     one is rejected rather than silently flattened.
 *   - Transactions do not run concurrently: each executes its queued
 *     requests to completion. Nothing observable depends on interleaving
 *     two transactions in one page.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, needsCtor = nsk.needsCtor,
      nsSetTimeout = nsk.nsSetTimeout, tick = nsk.tick;

  if (needsCtor('indexedDB', function () { }) || !global.indexedDB) {
    (function () {
      var DB_PREFIX = '__nsidb__:';
      var DB_INDEX_KEY = '__nsidb__names';

      function idbError(name, message) {
        var e = new Error(message || name);
        e.name = name;
        return e;
      }

      /* ---- key type ordering (Indexed Database, "compare two keys") ----
       *
       * The order between TYPES is fixed by the spec and is not the order
       * JavaScript's own comparison would give: every number sorts before
       * every date, which sorts before every string, which sorts before
       * every array. Cursors walk in this order, so getting it wrong is not
       * a detail -- it changes which record `openCursor().continue()` lands
       * on next.
       */
      function keyType(k) {
        if (typeof k === 'number') { return 0; }
        if (k instanceof Date) { return 1; }
        if (typeof k === 'string') { return 2; }
        if (Array.isArray(k)) { return 4; }
        return -1;
      }

      function validKey(k) {
        var t = keyType(k);

        if (t === 0) { return !isNaN(k); }
        if (t === 1) { return !isNaN(k.getTime()); }
        if (t === 2) { return true; }
        if (t === 4) {
          for (var i = 0; i < k.length; i++) {
            if (!validKey(k[i])) { return false; }
          }
          return true;
        }
        return false;
      }

      function cmpKeys(a, b) {
        var ta = keyType(a), tb = keyType(b);

        if (ta !== tb) { return ta < tb ? -1 : 1; }

        if (ta === 0) { return a < b ? -1 : (a > b ? 1 : 0); }
        if (ta === 1) {
          var x = a.getTime(), y = b.getTime();
          return x < y ? -1 : (x > y ? 1 : 0);
        }
        if (ta === 2) { return a < b ? -1 : (a > b ? 1 : 0); }

        var n = Math.min(a.length, b.length);
        for (var i = 0; i < n; i++) {
          var c = cmpKeys(a[i], b[i]);
          if (c !== 0) { return c; }
        }
        return a.length < b.length ? -1 : (a.length > b.length ? 1 : 0);
      }

      /* ---- key paths ---- */

      function extractKey(value, keyPath) {
        var i;

        if (Array.isArray(keyPath)) {
          var out = [];
          for (i = 0; i < keyPath.length; i++) {
            var part = extractKey(value, keyPath[i]);
            if (part === undefined) { return undefined; }
            out.push(part);
          }
          return out;
        }

        if (keyPath === '') { return value; }

        var segs = String(keyPath).split('.');
        var cur = value;
        for (i = 0; i < segs.length; i++) {
          if (cur === null || cur === undefined ||
              typeof cur !== 'object') {
            return undefined;
          }
          cur = cur[segs[i]];
        }
        return cur;
      }

      /* Write a generated key back into the value, which is what
       * autoIncrement with a keyPath is defined to do -- and what code
       * relies on when it reads `obj.id` off the object it just put. */
      function injectKey(value, keyPath, key) {
        var segs = String(keyPath).split('.');
        var cur = value;

        for (var i = 0; i < segs.length - 1; i++) {
          if (cur[segs[i]] === undefined || cur[segs[i]] === null) {
            cur[segs[i]] = {};
          }
          cur = cur[segs[i]];
        }
        cur[segs[segs.length - 1]] = key;
      }

      /* ---- structured clone ----
       *
       * What a store holds is a structured clone of the value, and the
       * structured clone algorithm is not JSON's: a cyclic object graph is
       * legal and comes back cyclic, a shared reference stays shared, and a
       * Uint8Array comes back a Uint8Array. The walk here used to throw
       * DataCloneError at the first cycle and flatten every typed array into
       * a plain object -- between them, most of what a real application
       * stores. web.telegram.org/k keeps its session that way, and every
       * account's transaction failed on it.
       *
       * structuredClone() already implements the algorithm properly further
       * down this file, so use it; the walk below stays only for an engine
       * that somehow has neither.
       */
      function clone(v) {
        if (typeof global.structuredClone === 'function') {
          return global.structuredClone(v);
        }
        return cloneFallback(v, []);
      }

      function cloneFallback(v, seen) {
        var i, out, k;

        if (v === null || typeof v !== 'object') {
          if (typeof v === 'function' || typeof v === 'symbol') {
            throw idbError('DataCloneError',
                           'value could not be cloned');
          }
          return v;
        }

        if (v instanceof Date) { return new Date(v.getTime()); }
        if (v instanceof RegExp) { return new RegExp(v.source, v.flags); }

        seen = seen || [];
        for (i = 0; i < seen.length; i++) {
          if (seen[i] === v) {
            throw idbError('DataCloneError',
                           'cyclic value could not be cloned');
          }
        }
        seen.push(v);

        if (Array.isArray(v)) {
          out = [];
          for (i = 0; i < v.length; i++) {
            out.push(cloneFallback(v[i], seen));
          }
        } else {
          out = {};
          for (k in v) {
            if (Object.prototype.hasOwnProperty.call(v, k)) {
              out[k] = cloneFallback(v[k], seen);
            }
          }
        }

        seen.pop();
        return out;
      }

      /* ---- persistence ----
       *
       * The backing store is localStorage, so the graph has to survive as
       * text -- and JSON on its own cannot carry what a clone is allowed to
       * be. It has no Date, no typed array, no Map, no undefined, and it
       * throws on the first cycle. A database is written as a flat table
       * instead: every object claims its slot before its contents are
       * walked, so a reference back to an ancestor is nothing but an index,
       * and a graph that was shared stays shared when it comes back.
       */
      var IDB_TA_NAMES = ['Int8Array', 'Uint8Array', 'Uint8ClampedArray',
                          'Int16Array', 'Uint16Array', 'Int32Array',
                          'Uint32Array', 'Float32Array', 'Float64Array'];

      /* Bytes go out base64 where the global has btoa (three quarters of the
       * characters a JSON array of numbers would take) and as numbers where
       * it does not -- a worker scope need not carry btoa. */
      function bytesOut(bytes) {
        var chunk = 4096;
        var s = '';
        var arr = [];
        var i;

        if (typeof global.btoa === 'function') {
          try {
            for (i = 0; i < bytes.length; i += chunk) {
              s += String.fromCharCode.apply(null,
                     Array.prototype.slice.call(bytes, i, i + chunk));
            }
            return { b64: global.btoa(s) };
          } catch (e) { }
        }

        for (i = 0; i < bytes.length; i++) { arr.push(bytes[i]); }
        return { arr: arr };
      }

      function bytesIn(enc) {
        var bin, n, out, i;

        if (enc && typeof enc.b64 === 'string' &&
            typeof global.atob === 'function') {
          bin = global.atob(enc.b64);
          n = bin.length;
          out = new global.Uint8Array(n);
          for (i = 0; i < n; i++) { out[i] = bin.charCodeAt(i); }
          return out;
        }
        if (enc && Array.isArray(enc.arr)) {
          return new global.Uint8Array(enc.arr);
        }
        return new global.Uint8Array(0);
      }

      function taName(x) {
        var i;

        if (typeof global.DataView === 'function' &&
            x instanceof global.DataView) {
          return 'DataView';
        }
        for (i = 0; i < IDB_TA_NAMES.length; i++) {
          if (typeof global[IDB_TA_NAMES[i]] === 'function' &&
              x instanceof global[IDB_TA_NAMES[i]]) {
            return IDB_TA_NAMES[i];
          }
        }
        return 'Uint8Array';
      }

      /* Record kinds in the table: d Date, r RegExp, b ArrayBuffer, a typed
       * array or DataView, m Map, s Set, l Array, o plain object. */
      function encode(v) {
        return JSON.stringify(encodeDoc(v, false));
      }

      /* The idb:2 document for one value, as an object. `strict` is for a
       * value being stored: a function or symbol anywhere in it is a
       * DataCloneError, as the structured clone put() used to take would
       * have raised -- instead of the null a lenient encode writes. */
      /* Telegram Web A stores its whole state through here from idle
       * callbacks, tens of thousands of objects at a time: this walk was the
       * top of the profile in 16-37 s freezes (2026-09-13). So the
       * constructors are read off `global` once per document rather than
       * per object, one Map lookup does what has()+get() did, and plain
       * objects and arrays -- nearly everything -- are recognised before
       * the instanceof chain. The document is unchanged, byte for byte. */
      function encodeDoc(v, strict) {
        var table = [];
        var MapC = (typeof global.Map === 'function') ? global.Map : null;
        var SetC = (typeof global.Set === 'function') ? global.Set : null;
        var ABC = (typeof global.ArrayBuffer === 'function') ?
                  global.ArrayBuffer : null;
        var isView = (ABC && ABC.isView) ? ABC.isView : null;
        var OP = Object.prototype;
        var seen = MapC ? new MapC() : null;
        var list = [];
        var idx = [];

        function val(x) {
          var t = typeof x;
          var at, i;

          if (t === 'string' || t === 'boolean' || x === null) { return x; }
          if (x === undefined) { return { u: 1 }; }
          if (t === 'number') {
            /* NaN and the infinities are not JSON numbers; they come back
             * as JSON null, which is a different value. */
            return (x === x && x !== Infinity && x !== -Infinity) ? x
                                                   : { f: String(x) };
          }
          if (t === 'bigint') { return { g: x.toString() }; }
          if (t !== 'object') {
            if (strict && (t === 'function' || t === 'symbol')) {
              throw idbError('DataCloneError',
                             'value could not be cloned');
            }
            return null;
          }

          /* The slot is claimed before descending, so a child that points
           * back here finds the index rather than recursing forever. */
          if (seen) {
            at = seen.get(x);
            if (at !== undefined) { return { $: at }; }
            at = table.length;
            table.push(null);
            seen.set(x, at);
          } else {
            for (i = 0; i < list.length; i++) {
              if (list[i] === x) { return { $: idx[i] }; }
            }
            at = table.length;
            table.push(null);
            list.push(x);
            idx.push(at);
          }
          table[at] = rec(x);
          return { $: at };
        }

        function rec(x) {
          var out, i, k, ks, n, p;

          if (Array.isArray(x)) {
            n = x.length;
            out = new Array(n);
            for (i = 0; i < n; i++) { out[i] = val(x[i]); }
            return { l: out };
          }

          /* Object.keys() is the own enumerable string keys in for-in
           * order, which is what the loop at the bottom produces. */
          p = Object.getPrototypeOf(x);
          if (p === OP || p === null) {
            ks = Object.keys(x);
            out = {};
            for (i = 0; i < ks.length; i++) {
              k = ks[i];
              out[k] = val(x[k]);
            }
            return { o: out };
          }

          if (x instanceof Date) { return { d: x.getTime() }; }
          if (x instanceof RegExp) { return { r: [x.source, x.flags] }; }

          if (ABC) {
            if (x instanceof ABC) {
              return { b: bytesOut(new global.Uint8Array(x)) };
            }
            if (isView && isView(x)) {
              return { a: [taName(x),
                           bytesOut(new global.Uint8Array(x.buffer,
                                                          x.byteOffset,
                                                          x.byteLength))] };
            }
          }

          if (MapC && x instanceof MapC) {
            out = [];
            x.forEach(function (mv, mk) { out.push([val(mk), val(mv)]); });
            return { m: out };
          }
          if (SetC && x instanceof SetC) {
            out = [];
            x.forEach(function (sv) { out.push(val(sv)); });
            return { s: out };
          }

          out = {};
          for (k in x) {
            if (OP.hasOwnProperty.call(x, k)) {
              out[k] = val(x[k]);
            }
          }
          return { o: out };
        }

        return { idb: 2, v: val(v), t: table };
      }

      function decode(s) {
        var doc;

        if (s === null || s === undefined) { return null; }
        try { doc = JSON.parse(s); } catch (e) { return null; }
        return decodeDoc(doc, s);
      }

      /* The value a parsed document holds. `s`, the text it came from, is
       * only for the legacy fallback. */
      function decodeDoc(doc, s) {
        var shells, i;

        /* Anything a previous build wrote is plain JSON with the old date
         * tag, and still has to load. */
        if (!doc || typeof doc !== 'object' || doc.idb !== 2 ||
            !Array.isArray(doc.t)) {
          return decodeLegacy(s);
        }

        function un(x) {
          if (x === null || typeof x !== 'object') { return x; }
          if (typeof x.$ === 'number') { return shells[x.$]; }
          if (x.u === 1) { return undefined; }
          if (typeof x.f === 'string') { return Number(x.f); }
          if (typeof x.g === 'string') {
            return (typeof global.BigInt === 'function') ?
              global.BigInt(x.g) : Number(x.g);
          }
          return null;
        }

        /* Two passes, because a cycle can only be joined up once both ends
         * exist: every record becomes an empty object of the right kind
         * first, and the contents are poured in afterwards. */
        function shell(r) {
          var C, bytes, per;

          if (!r || typeof r !== 'object') { return null; }
          if ('d' in r) { return new Date(r.d); }
          if ('r' in r) { return new RegExp(r.r[0], r.r[1]); }
          if ('b' in r) { return bytesIn(r.b).buffer; }
          if ('a' in r) {
            bytes = bytesIn(r.a[1]);
            if (r.a[0] === 'DataView' &&
                typeof global.DataView === 'function') {
              return new global.DataView(bytes.buffer, 0, bytes.byteLength);
            }
            C = global[r.a[0]];
            if (typeof C !== 'function') { C = global.Uint8Array; }
            per = C.BYTES_PER_ELEMENT || 1;
            return new C(bytes.buffer, 0, bytes.byteLength / per);
          }
          if ('m' in r) {
            return (typeof global.Map === 'function') ? new global.Map() : {};
          }
          if ('s' in r) {
            return (typeof global.Set === 'function') ? new global.Set() : [];
          }
          if ('l' in r) { return []; }
          return {};
        }

        function fill(r, obj) {
          var i, k;

          if (!r || typeof r !== 'object' || obj === null ||
              typeof obj !== 'object') {
            return;
          }
          if ('m' in r && typeof obj.set === 'function') {
            for (i = 0; i < r.m.length; i++) {
              obj.set(un(r.m[i][0]), un(r.m[i][1]));
            }
          } else if ('s' in r && typeof obj.add === 'function') {
            for (i = 0; i < r.s.length; i++) { obj.add(un(r.s[i])); }
          } else if ('l' in r) {
            for (i = 0; i < r.l.length; i++) { obj.push(un(r.l[i])); }
          } else if ('o' in r) {
            for (k in r.o) {
              if (Object.prototype.hasOwnProperty.call(r.o, k)) {
                obj[k] = un(r.o[k]);
              }
            }
          }
        }

        shells = [];
        for (i = 0; i < doc.t.length; i++) { shells.push(shell(doc.t[i])); }
        for (i = 0; i < doc.t.length; i++) { fill(doc.t[i], shells[i]); }

        return un(doc.v);
      }

      function decodeLegacy(s) {
        try {
          return JSON.parse(s, function (k, val) {
            if (val && typeof val === 'object' &&
                typeof val.__idbDate === 'number') {
              return new Date(val.__idbDate);
            }
            return val;
          });
        } catch (e) {
          return null;
        }
      }

      function storage() {
        try { return global.localStorage; } catch (e) { return null; }
      }

      /* One stored record.
       *
       * A database used to be one object graph, walked and serialised whole
       * on every read-write commit, and every put() also ran a structured
       * clone of its value first. web.telegram.org keeps a megabyte-sized
       * state object in IndexedDB and rewrites it every few seconds: once
       * its AES went native, those two walks were the biggest JS cost of
       * the page (2026-09-13, ~2900 profiler samples in one session).
       *
       * So a record keeps the serialised form of its value. put() encodes
       * the value once -- which is also the snapshot the clone was there to
       * take -- and the object is only rebuilt from that when something
       * reads it. A commit joins the texts it already has, and encodes only
       * records that hold a live object and no text yet (the autoIncrement
       * path, which must write the generated key into a clone).
       */
      function IdbRecord(key, value, doc, text, keyDoc) {
        this.key = key;
        this._v = value;
        this._doc = doc;	/* parsed idb:2 document, or undefined */
        this._text = text;	/* its JSON text, or undefined */
        this._keyDoc = keyDoc;
        this._keyText = undefined;
        this._has = (doc === undefined && text === undefined);
      }

      Object.defineProperty(IdbRecord.prototype, 'value', {
        get: function () {
          if (!this._has) {
            this._v = decodeDoc(this._doc !== undefined ? this._doc :
                                JSON.parse(this._text));
            this._has = true;
          }
          return this._v;
        },
        configurable: true
      });

      IdbRecord.prototype.valueText = function () {
        if (this._text === undefined) {
          this._text = JSON.stringify(this._doc !== undefined ? this._doc :
                                      encodeDoc(this._v, false));
          this._doc = undefined;
        }
        return this._text;
      };

      IdbRecord.prototype.keyText = function () {
        if (this._keyText === undefined) {
          this._keyText = JSON.stringify(this._keyDoc !== undefined ?
                                         this._keyDoc :
                                         encodeDoc(this.key, false));
          this._keyDoc = undefined;
        }
        return this._keyText;
      };

      /* idb:3 -- the database's shape as plain JSON, each record a
       * [key document, value document] pair. Built as text so a record's
       * cached text goes in as it is. */
      function encodeDB(data) {
        var parts = ['{"idb":3,"version":', JSON.stringify(data.version),
                     ',"stores":{'];
        var first = true;
        var sn, st, i, recs;

        for (sn in data.stores) {
          if (!Object.prototype.hasOwnProperty.call(data.stores, sn)) {
            continue;
          }
          st = data.stores[sn];
          recs = st.records;
          parts.push((first ? '' : ',') + JSON.stringify(sn) +
                     ':{"keyPath":' + JSON.stringify(st.keyPath) +
                     ',"autoIncrement":' + (st.autoIncrement ? 'true' : 'false') +
                     ',"nextKey":' + JSON.stringify(st.nextKey) +
                     ',"indexes":' + JSON.stringify(st.indexes || {}) +
                     ',"records":[');
          for (i = 0; i < recs.length; i++) {
            parts.push((i ? ',[' : '[') + recs[i].keyText() + ',' +
                       recs[i].valueText() + ']');
          }
          parts.push(']}');
          first = false;
        }
        parts.push('}}');
        return parts.join('');
      }

      function dbFromV3(doc) {
        var data = { version: doc.version, stores: {} };
        var sn, st, pairs, recs, i;

        for (sn in doc.stores) {
          if (!Object.prototype.hasOwnProperty.call(doc.stores, sn)) {
            continue;
          }
          st = doc.stores[sn] || {};
          pairs = Array.isArray(st.records) ? st.records : [];
          recs = [];
          for (i = 0; i < pairs.length; i++) {
            recs.push(new IdbRecord(decodeDoc(pairs[i][0]), undefined,
                                    pairs[i][1], undefined, pairs[i][0]));
          }
          data.stores[sn] = {
            keyPath: (st.keyPath === undefined) ? null : st.keyPath,
            autoIncrement: !!st.autoIncrement,
            nextKey: (typeof st.nextKey === 'number') ? st.nextKey : 1,
            records: recs,
            indexes: st.indexes || {}
          };
        }
        return data;
      }

      /* What an earlier build wrote -- the whole database as one idb:2
       * graph, or older plain JSON -- with its records made IdbRecords.
       * They carry no text yet and are encoded at the next commit. */
      function dbFromLegacy(data) {
        var sn, st, i;

        if (!data || typeof data !== 'object' || !data.stores) {
          return null;
        }
        for (sn in data.stores) {
          if (!Object.prototype.hasOwnProperty.call(data.stores, sn)) {
            continue;
          }
          st = data.stores[sn];
          if (!st || !Array.isArray(st.records)) { continue; }
          for (i = 0; i < st.records.length; i++) {
            st.records[i] = new IdbRecord(st.records[i].key,
                                          st.records[i].value);
          }
        }
        return data;
      }

      function loadDB(name) {
        var s = storage();
        var text, doc;

        if (!s) { return null; }
        text = s.getItem(DB_PREFIX + name);
        if (text === null || text === undefined) { return null; }
        try { doc = JSON.parse(text); } catch (e) { return null; }
        if (doc && doc.idb === 3 && doc.stores &&
            typeof doc.stores === 'object') {
          return dbFromV3(doc);
        }
        return dbFromLegacy(decodeDoc(doc, text));
      }

      function saveDB(name, data) {
        var s = storage();

        if (!s) { return; }
        try {
          s.setItem(DB_PREFIX + name, encodeDB(data));
          rememberName(name);
        } catch (e) {
          throw idbError('QuotaExceededError',
                         'the database does not fit in storage');
        }
      }

      /* localStorage has no prefix scan, so the set of database names is
       * kept alongside them -- databases() has to answer from something. */
      function rememberName(name) {
        var s = storage();
        var names;

        if (!s) { return; }
        names = decode(s.getItem(DB_INDEX_KEY)) || [];
        if (names.indexOf(name) < 0) {
          names.push(name);
          try { s.setItem(DB_INDEX_KEY, encode(names)); } catch (e) { }
        }
      }

      function forgetName(name) {
        var s = storage();
        var names, i;

        if (!s) { return; }
        names = decode(s.getItem(DB_INDEX_KEY)) || [];
        i = names.indexOf(name);
        if (i >= 0) {
          names.splice(i, 1);
          try { s.setItem(DB_INDEX_KEY, encode(names)); } catch (e) { }
        }
      }

      /* ---- events ---- */

      function EventTargetish() {
        this._listeners = {};
      }

      EventTargetish.prototype.addEventListener = function (type, fn) {
        if (typeof fn !== 'function') { return; }
        if (!this._listeners[type]) { this._listeners[type] = []; }
        this._listeners[type].push(fn);
      };

      EventTargetish.prototype.removeEventListener = function (type, fn) {
        var a = this._listeners[type];
        var i;

        if (!a) { return; }
        for (i = 0; i < a.length; i++) {
          if (a[i] === fn) { a.splice(i, 1); return; }
        }
      };

      EventTargetish.prototype.dispatchEvent = function (ev) {
        var handler = this['on' + ev.type];
        var a = this._listeners[ev.type];
        var i;

        ev.target = ev.target || this;
        ev.currentTarget = this;

        if (typeof handler === 'function') {
          try { handler.call(this, ev); } catch (e) { }
        }
        if (a) {
          a = a.slice();
          for (i = 0; i < a.length; i++) {
            try { a[i].call(this, ev); } catch (e) { }
          }
        }
        return true;
      };

      function makeEvent(type, extra) {
        var ev = { type: type, bubbles: false, cancelable: false };
        var k;

        if (extra) {
          for (k in extra) {
            if (Object.prototype.hasOwnProperty.call(extra, k)) {
              ev[k] = extra[k];
            }
          }
        }
        ev.preventDefault = function () { };
        ev.stopPropagation = function () { };
        return ev;
      }

      /* ---- IDBRequest ---- */

      function IDBRequest(source, transaction) {
        EventTargetish.call(this);
        this.result = undefined;
        this.error = null;
        this.source = source || null;
        this.transaction = transaction || null;
        this.readyState = 'pending';
        this.onsuccess = null;
        this.onerror = null;
      }
      IDBRequest.prototype = Object.create(EventTargetish.prototype);
      IDBRequest.prototype.constructor = IDBRequest;

      function IDBOpenDBRequest() {
        IDBRequest.apply(this, arguments);
        this.onupgradeneeded = null;
        this.onblocked = null;
      }
      IDBOpenDBRequest.prototype = Object.create(IDBRequest.prototype);
      IDBOpenDBRequest.prototype.constructor = IDBOpenDBRequest;

      function succeed(req, result) {
        req.readyState = 'done';
        req.result = result;
        req.error = null;
        req.dispatchEvent(makeEvent('success', { target: req }));
      }

      function failRequest(req, err) {
        req.readyState = 'done';
        req.result = undefined;
        req.error = err;
        req.dispatchEvent(makeEvent('error', { target: req }));
      }

      /* ---- IDBKeyRange ---- */

      function IDBKeyRange(lower, upper, lowerOpen, upperOpen) {
        this.lower = lower;
        this.upper = upper;
        this.lowerOpen = !!lowerOpen;
        this.upperOpen = !!upperOpen;
      }

      IDBKeyRange.only = function (v) {
        if (!validKey(v)) { throw idbError('DataError', 'invalid key'); }
        return new IDBKeyRange(v, v, false, false);
      };
      IDBKeyRange.lowerBound = function (v, open) {
        if (!validKey(v)) { throw idbError('DataError', 'invalid key'); }
        return new IDBKeyRange(v, undefined, open, true);
      };
      IDBKeyRange.upperBound = function (v, open) {
        if (!validKey(v)) { throw idbError('DataError', 'invalid key'); }
        return new IDBKeyRange(undefined, v, true, open);
      };
      IDBKeyRange.bound = function (l, u, lo, uo) {
        if (!validKey(l) || !validKey(u)) {
          throw idbError('DataError', 'invalid key');
        }
        if (cmpKeys(l, u) > 0) {
          throw idbError('DataError', 'lower bound exceeds upper bound');
        }
        return new IDBKeyRange(l, u, lo, uo);
      };
      IDBKeyRange.prototype.includes = function (k) {
        return inRange(k, this);
      };

      function inRange(key, range) {
        var c;

        if (range === null || range === undefined) { return true; }
        if (!(range instanceof IDBKeyRange)) {
          return cmpKeys(key, range) === 0;
        }
        if (range.lower !== undefined) {
          c = cmpKeys(key, range.lower);
          if (c < 0 || (c === 0 && range.lowerOpen)) { return false; }
        }
        if (range.upper !== undefined) {
          c = cmpKeys(key, range.upper);
          if (c > 0 || (c === 0 && range.upperOpen)) { return false; }
        }
        return true;
      }

      /* ---- records ---- */

      function findIndexFor(records, key) {
        var lo = 0, hi = records.length;

        while (lo < hi) {
          var mid = (lo + hi) >> 1;
          if (cmpKeys(records[mid].key, key) < 0) { lo = mid + 1; }
          else { hi = mid; }
        }
        return lo;
      }

      function getRecord(store, key) {
        var i = findIndexFor(store.records, key);

        if (i < store.records.length &&
            cmpKeys(store.records[i].key, key) === 0) {
          return store.records[i];
        }
        return null;
      }

      function putRecord(store, rec) {
        var i = findIndexFor(store.records, rec.key);

        if (i < store.records.length &&
            cmpKeys(store.records[i].key, rec.key) === 0) {
          store.records[i] = rec;
        } else {
          store.records.splice(i, 0, rec);
        }
      }

      function hasUniqueIndex(d) {
        for (var n in d.indexes) {
          if (Object.prototype.hasOwnProperty.call(d.indexes, n) &&
              d.indexes[n].unique) {
            return true;
          }
        }
        return false;
      }

      /* What put()/add() keep of the value, taken when they are CALLED.
       *
       * The spec clones the value synchronously in put() itself; this used
       * to clone inside the queued request, so a caller that changed the
       * object right after put() -- the ordinary thing to do -- had the
       * change stored. Now the value is encoded on the spot (which throws a
       * DataCloneError from put(), where the spec throws it), and the
       * queued part only works out the key and stores the record.
       *
       * The key and the unique-index checks read the value too, so they get
       * a stand-in with the same answers: a clone when a key is generated
       * into the value, the decoded snapshot when a unique index or an array
       * key path needs arbitrary fields, and otherwise an object holding
       * just the key -- the case that matters, a keyval store, pays for no
       * second walk. */
      function snapshotValue(store, value, key) {
        var d = store._data;
        var inline = d.keyPath !== null && d.keyPath !== undefined;
        var snap = { key: key };
        var k;

        if (key !== null && typeof key === 'object') {
          snap.key = clone(key);
        }
        if (d.autoIncrement && inline) {
          snap.probe = clone(value);
          snap.live = true;
          return snap;
        }

        snap.doc = encodeDoc(value, true);
        if (hasUniqueIndex(d) || (inline && Array.isArray(d.keyPath))) {
          snap.probe = decodeDoc(snap.doc);
        } else if (inline) {
          k = extractKey(value, d.keyPath);
          snap.probe = {};
          if (k !== undefined) {
            injectKey(snap.probe, d.keyPath,
                      (k !== null && typeof k === 'object') ? clone(k) : k);
          }
        } else {
          snap.probe = null;
        }
        return snap;
      }

      /* The record for a snapshot, when the request runs. */
      function makeRecord(store, snap, adding) {
        var k = store._keyFor(snap.probe, snap.key, adding);

        store._checkUnique(snap.probe, k);
        if (snap.live) {
          return new IdbRecord(k, snap.probe);
        }
        if (k !== null && typeof k === 'object' && snap.key === undefined) {
          k = clone(k);
        }
        return new IdbRecord(k, undefined, snap.doc);
      }

      /* Index entries are derived on demand rather than maintained, which
       * keeps every write path from having to know about every index. The
       * cost is a scan per index query; the stores this browser will ever
       * hold are small enough that the simplicity is worth more. */
      function indexEntries(store, idx) {
        var out = [];
        var i, j, k;

        for (i = 0; i < store.records.length; i++) {
          var rec = store.records[i];
          k = extractKey(rec.value, idx.keyPath);

          if (k === undefined) { continue; }

          if (idx.multiEntry && Array.isArray(k)) {
            for (j = 0; j < k.length; j++) {
              if (validKey(k[j])) {
                out.push({ key: k[j], primaryKey: rec.key,
                           value: rec.value });
              }
            }
          } else if (validKey(k)) {
            out.push({ key: k, primaryKey: rec.key, value: rec.value });
          }
        }

        out.sort(function (a, b) {
          var c = cmpKeys(a.key, b.key);
          return c !== 0 ? c : cmpKeys(a.primaryKey, b.primaryKey);
        });

        return out;
      }

      /* ---- IDBCursor ---- */

      function IDBCursor(source, req, entries, direction, withValue) {
        this.source = source;
        this.direction = direction;
        this._req = req;
        this._entries = entries;
        this._i = -1;
        this._withValue = withValue;
        this.key = undefined;
        this.primaryKey = undefined;
        if (withValue) { this.value = undefined; }
      }

      IDBCursor.prototype._step = function (target, count) {
        var n = count || 1;

        while (n > 0) {
          this._i++;
          if (this._i >= this._entries.length) {
            this.key = undefined;
            this.primaryKey = undefined;
            if (this._withValue) { this.value = undefined; }
            succeed(this._req, null);
            return;
          }
          if (target !== undefined &&
              cmpKeys(this._entries[this._i].key, target) < 0) {
            continue;
          }
          n--;
        }

        var e = this._entries[this._i];
        this.key = e.key;
        this.primaryKey = e.primaryKey;
        if (this._withValue) { this.value = e.value; }
        succeed(this._req, this);
      };

      IDBCursor.prototype.continue = function (key) {
        var self = this;
        this._req.readyState = 'pending';
        tick(function () { self._step(key, 1); });
      };

      IDBCursor.prototype.advance = function (count) {
        var self = this;
        if (!(count > 0)) {
          throw idbError('TypeError', 'advance() needs a positive count');
        }
        this._req.readyState = 'pending';
        tick(function () { self._step(undefined, count); });
      };

      IDBCursor.prototype.update = function (value) {
        var store = this.source._store ? this.source._store : this.source;
        return store.put(value, store._data.keyPath === null
                                ? this.primaryKey : undefined);
      };

      IDBCursor.prototype.delete = function () {
        var store = this.source._store ? this.source._store : this.source;
        return store.delete(this.primaryKey);
      };

      /* ---- IDBIndex ---- */

      function IDBIndex(store, name, data) {
        this._store = store;
        this._data = data;
        this.name = name;
        this.objectStore = store;
        this.keyPath = data.keyPath;
        this.unique = !!data.unique;
        this.multiEntry = !!data.multiEntry;
      }

      IDBIndex.prototype._entries = function () {
        return indexEntries(this._store._data, this._data);
      };

      IDBIndex.prototype.get = function (key) {
        var self = this;
        return self._store._request(function () {
          var e = self._entries();
          for (var i = 0; i < e.length; i++) {
            if (inRange(e[i].key, key)) { return e[i].value; }
          }
          return undefined;
        }, self);
      };

      IDBIndex.prototype.getKey = function (key) {
        var self = this;
        return self._store._request(function () {
          var e = self._entries();
          for (var i = 0; i < e.length; i++) {
            if (inRange(e[i].key, key)) { return e[i].primaryKey; }
          }
          return undefined;
        }, self);
      };

      IDBIndex.prototype.getAll = function (query, count) {
        var self = this;
        return self._store._request(function () {
          var e = self._entries(), out = [];
          for (var i = 0; i < e.length; i++) {
            if (inRange(e[i].key, query)) { out.push(e[i].value); }
            if (count && out.length >= count) { break; }
          }
          return out;
        }, self);
      };

      IDBIndex.prototype.getAllKeys = function (query, count) {
        var self = this;
        return self._store._request(function () {
          var e = self._entries(), out = [];
          for (var i = 0; i < e.length; i++) {
            if (inRange(e[i].key, query)) { out.push(e[i].primaryKey); }
            if (count && out.length >= count) { break; }
          }
          return out;
        }, self);
      };

      IDBIndex.prototype.count = function (query) {
        var self = this;
        return self._store._request(function () {
          var e = self._entries(), n = 0;
          for (var i = 0; i < e.length; i++) {
            if (inRange(e[i].key, query)) { n++; }
          }
          return n;
        }, self);
      };

      IDBIndex.prototype.openCursor = function (range, direction) {
        return openCursorOn(this, this._store, range, direction, true);
      };

      IDBIndex.prototype.openKeyCursor = function (range, direction) {
        return openCursorOn(this, this._store, range, direction, false);
      };

      function filterEntries(entries, range, direction) {
        var out = [];
        var i;

        for (i = 0; i < entries.length; i++) {
          if (inRange(entries[i].key, range)) { out.push(entries[i]); }
        }
        if (direction === 'prev' || direction === 'prevunique') {
          out.reverse();
        }
        if (direction === 'nextunique' || direction === 'prevunique') {
          var uniq = [];
          for (i = 0; i < out.length; i++) {
            if (i === 0 || cmpKeys(out[i].key, out[i - 1].key) !== 0) {
              uniq.push(out[i]);
            }
          }
          out = uniq;
        }
        return out;
      }

      function openCursorOn(source, store, range, direction, withValue) {
        var dir = direction || 'next';
        var entries = (source instanceof IDBIndex)
          ? source._entries()
          : store._data.records.map(function (r) {
              return { key: r.key, primaryKey: r.key,
                       get value() { return r.value; } };
            });
        var req = new IDBRequest(source, store.transaction);

        entries = filterEntries(entries, range, dir);

        store.transaction._queue(req, function () {
          var cursor = new IDBCursor(source, req, entries, dir, withValue);
          cursor._step(undefined, 1);
          return undefined;	/* the cursor delivers its own result */
        }, true);

        return req;
      }

      /* ---- IDBObjectStore ---- */

      function IDBObjectStore(transaction, name, data) {
        this.transaction = transaction;
        this.name = name;
        this._data = data;
        this.keyPath = data.keyPath;
        this.autoIncrement = !!data.autoIncrement;
      }

      Object.defineProperty(IDBObjectStore.prototype, 'indexNames', {
        get: function () {
          var out = [];
          for (var k in this._data.indexes) {
            if (Object.prototype.hasOwnProperty.call(this._data.indexes, k)) {
              out.push(k);
            }
          }
          out.sort();
          out.contains = function (n) { return this.indexOf(n) >= 0; };
          return out;
        },
        configurable: true
      });

      /* Queue an operation on the transaction and hand back its request. */
      IDBObjectStore.prototype._request = function (fn, source) {
        var req = new IDBRequest(source || this, this.transaction);

        this.transaction._queue(req, fn, false);
        return req;
      };

      IDBObjectStore.prototype._writable = function () {
        if (this.transaction.mode === 'readonly') {
          throw idbError('ReadOnlyError',
                         'the transaction is read-only');
        }
      };

      /* Work out the key for a value being stored, applying the store's
       * keyPath and autoIncrement exactly as the spec's "store a record"
       * step does -- including writing a generated key back into the value
       * when there is a key path to write it to. */
      IDBObjectStore.prototype._keyFor = function (value, key, adding) {
        var d = this._data;

        if (d.keyPath !== null && d.keyPath !== undefined) {
          if (key !== undefined) {
            throw idbError('DataError',
                           'the store uses in-line keys');
          }
          key = extractKey(value, d.keyPath);
          if (key === undefined) {
            if (!d.autoIncrement) {
              throw idbError('DataError',
                             'no key could be extracted');
            }
            key = d.nextKey++;
            if (!Array.isArray(d.keyPath)) {
              injectKey(value, d.keyPath, key);
            }
          }
        } else if (key === undefined) {
          if (!d.autoIncrement) {
            throw idbError('DataError', 'a key is required');
          }
          key = d.nextKey++;
        }

        if (!validKey(key)) {
          throw idbError('DataError', 'invalid key');
        }

        if (typeof key === 'number' && key >= d.nextKey) {
          d.nextKey = Math.floor(key) + 1;
        }

        if (adding && getRecord(d, key)) {
          throw idbError('ConstraintError',
                         'a record with that key already exists');
        }

        return key;
      };

      /* A unique index must reject a write that would give it two entries
       * with the same key -- checked here rather than at query time,
       * because ConstraintError is supposed to reach the caller. */
      IDBObjectStore.prototype._checkUnique = function (value, key) {
        var d = this._data;
        var name, idx, k, entries, i;

        for (name in d.indexes) {
          if (!Object.prototype.hasOwnProperty.call(d.indexes, name)) {
            continue;
          }
          idx = d.indexes[name];
          if (!idx.unique) { continue; }

          k = extractKey(value, idx.keyPath);
          if (k === undefined) { continue; }

          entries = indexEntries(d, idx);
          for (i = 0; i < entries.length; i++) {
            if (cmpKeys(entries[i].key, k) === 0 &&
                cmpKeys(entries[i].primaryKey, key) !== 0) {
              throw idbError('ConstraintError',
                             'index "' + name + '" requires unique keys');
            }
          }
        }
      };

      IDBObjectStore.prototype.add = function (value, key) {
        var self = this;
        this._writable();
        var snap = snapshotValue(this, value, key);
        return this._request(function () {
          var rec = makeRecord(self, snap, true);
          putRecord(self._data, rec);
          self.transaction._dirty = true;
          return rec.key;
        });
      };

      IDBObjectStore.prototype.put = function (value, key) {
        var self = this;
        this._writable();
        var snap = snapshotValue(this, value, key);
        return this._request(function () {
          var rec = makeRecord(self, snap, false);
          putRecord(self._data, rec);
          self.transaction._dirty = true;
          return rec.key;
        });
      };

      IDBObjectStore.prototype.get = function (query) {
        var self = this;
        return this._request(function () {
          var recs = self._data.records;
          for (var i = 0; i < recs.length; i++) {
            if (inRange(recs[i].key, query)) { return recs[i].value; }
          }
          return undefined;
        });
      };

      IDBObjectStore.prototype.getKey = function (query) {
        var self = this;
        return this._request(function () {
          var recs = self._data.records;
          for (var i = 0; i < recs.length; i++) {
            if (inRange(recs[i].key, query)) { return recs[i].key; }
          }
          return undefined;
        });
      };

      IDBObjectStore.prototype.getAll = function (query, count) {
        var self = this;
        return this._request(function () {
          var recs = self._data.records, out = [];
          for (var i = 0; i < recs.length; i++) {
            if (inRange(recs[i].key, query)) { out.push(recs[i].value); }
            if (count && out.length >= count) { break; }
          }
          return out;
        });
      };

      IDBObjectStore.prototype.getAllKeys = function (query, count) {
        var self = this;
        return this._request(function () {
          var recs = self._data.records, out = [];
          for (var i = 0; i < recs.length; i++) {
            if (inRange(recs[i].key, query)) { out.push(recs[i].key); }
            if (count && out.length >= count) { break; }
          }
          return out;
        });
      };

      IDBObjectStore.prototype.delete = function (query) {
        var self = this;
        this._writable();
        return this._request(function () {
          var recs = self._data.records, i;
          for (i = recs.length - 1; i >= 0; i--) {
            if (inRange(recs[i].key, query)) { recs.splice(i, 1); }
          }
          self.transaction._dirty = true;
          return undefined;
        });
      };

      IDBObjectStore.prototype.clear = function () {
        var self = this;
        this._writable();
        return this._request(function () {
          self._data.records = [];
          self.transaction._dirty = true;
          return undefined;
        });
      };

      IDBObjectStore.prototype.count = function (query) {
        var self = this;
        return this._request(function () {
          var recs = self._data.records, n = 0;
          for (var i = 0; i < recs.length; i++) {
            if (inRange(recs[i].key, query)) { n++; }
          }
          return n;
        });
      };

      IDBObjectStore.prototype.openCursor = function (range, direction) {
        return openCursorOn(this, this, range, direction, true);
      };

      IDBObjectStore.prototype.openKeyCursor = function (range, direction) {
        return openCursorOn(this, this, range, direction, false);
      };

      IDBObjectStore.prototype.index = function (name) {
        var d = this._data.indexes[name];

        if (!d) {
          throw idbError('NotFoundError',
                         'no index named "' + name + '"');
        }
        return new IDBIndex(this, name, d);
      };

      IDBObjectStore.prototype.createIndex = function (name, keyPath, opts) {
        if (this.transaction.mode !== 'versionchange') {
          throw idbError('InvalidStateError',
                         'createIndex requires a versionchange transaction');
        }
        if (this._data.indexes[name]) {
          throw idbError('ConstraintError',
                         'an index named "' + name + '" exists');
        }
        opts = opts || {};
        this._data.indexes[name] = {
          keyPath: keyPath,
          unique: !!opts.unique,
          multiEntry: !!opts.multiEntry
        };
        this.transaction._dirty = true;
        return new IDBIndex(this, name, this._data.indexes[name]);
      };

      IDBObjectStore.prototype.deleteIndex = function (name) {
        if (this.transaction.mode !== 'versionchange') {
          throw idbError('InvalidStateError',
                         'deleteIndex requires a versionchange transaction');
        }
        delete this._data.indexes[name];
        this.transaction._dirty = true;
      };

      /* ---- IDBTransaction ---- */

      function IDBTransaction(db, names, mode) {
        EventTargetish.call(this);
        this.db = db;
        this.mode = mode || 'readonly';
        this.error = null;
        this.oncomplete = null;
        this.onerror = null;
        this.onabort = null;
        this._names = names;
        this._ops = [];
        this._running = false;
        this._finished = false;
        this._dirty = false;
        this._snapshot = null;
        this.objectStoreNames = names.slice();
        this.objectStoreNames.contains = function (n) {
          return this.indexOf(n) >= 0;
        };
      }
      IDBTransaction.prototype = Object.create(EventTargetish.prototype);
      IDBTransaction.prototype.constructor = IDBTransaction;

      IDBTransaction.prototype.objectStore = function (name) {
        var d = this.db._data.stores[name];

        if (this._names.indexOf(name) < 0 || !d) {
          throw idbError('NotFoundError',
                         'the transaction does not span "' + name + '"');
        }
        return new IDBObjectStore(this, name, d);
      };

      IDBTransaction.prototype._queue = function (req, fn, ownResult) {
        var self = this;

        if (this._finished) {
          throw idbError('TransactionInactiveError',
                         'the transaction has finished');
        }

        this._ops.push({ req: req, fn: fn, own: ownResult });

        if (!this._running) {
          this._running = true;
          tick(function () { self._run(); });
        }
      };

      IDBTransaction.prototype._run = function () {
        var self = this;
        var op;

        if (this._finished) { return; }

        if (this._ops.length === 0) {
          this._commit();
          return;
        }

        op = this._ops.shift();

        try {
          var result = op.fn();
          if (!op.own) {
            succeed(op.req, result);
          }
        } catch (e) {
          this.error = e;
          failRequest(op.req, e);
          /* An unhandled request error aborts the transaction, which is
           * what makes a failed add() roll back the rest of the batch. */
          if (e && e.name !== 'AbortSignal') {
            this._abort(e);
            return;
          }
        }

        tick(function () { self._run(); });
      };

      IDBTransaction.prototype._commit = function () {
        if (this._finished) { return; }
        this._finished = true;
        this._running = false;

        if (this._dirty) {
          try {
            saveDB(this.db.name, this.db._data);
          } catch (e) {
            this.error = e;
            this.dispatchEvent(makeEvent('error', { target: this }));
            this.dispatchEvent(makeEvent('abort', { target: this }));
            return;
          }
        }

        this.dispatchEvent(makeEvent('complete', { target: this }));
      };

      IDBTransaction.prototype._abort = function (err) {
        if (this._finished) { return; }
        this._finished = true;
        this._running = false;
        this._ops = [];
        this.error = err || idbError('AbortError', 'transaction aborted');

        /* Roll back by rereading the database from storage: nothing this
         * transaction wrote was persisted, so the stored copy is the
         * pre-transaction state. */
        if (this._dirty) {
          var stored = loadDB(this.db.name);
          if (stored) { this.db._data = stored; }
        }

        this.dispatchEvent(makeEvent('abort', { target: this }));
      };

      IDBTransaction.prototype.abort = function () {
        var self = this;
        tick(function () { self._abort(null); });
      };

      IDBTransaction.prototype.commit = function () {
        var self = this;
        tick(function () { if (self._ops.length === 0) { self._commit(); } });
      };

      /* ---- IDBDatabase ---- */

      function IDBDatabase(name, data) {
        EventTargetish.call(this);
        this.name = name;
        this._data = data;
        this._closed = false;
        this.onversionchange = null;
        this.onabort = null;
        this.onerror = null;
        this.onclose = null;
      }
      IDBDatabase.prototype = Object.create(EventTargetish.prototype);
      IDBDatabase.prototype.constructor = IDBDatabase;

      Object.defineProperty(IDBDatabase.prototype, 'version', {
        get: function () { return this._data.version; },
        configurable: true
      });

      Object.defineProperty(IDBDatabase.prototype, 'objectStoreNames', {
        get: function () {
          var out = [];
          for (var k in this._data.stores) {
            if (Object.prototype.hasOwnProperty.call(this._data.stores, k)) {
              out.push(k);
            }
          }
          out.sort();
          out.contains = function (n) { return this.indexOf(n) >= 0; };
          return out;
        },
        configurable: true
      });

      IDBDatabase.prototype.transaction = function (names, mode) {
        var list = (typeof names === 'string') ? [names] : names.slice();
        var i;

        if (this._closed) {
          throw idbError('InvalidStateError', 'the database is closed');
        }
        for (i = 0; i < list.length; i++) {
          if (!this._data.stores[list[i]]) {
            throw idbError('NotFoundError',
                           'no object store named "' + list[i] + '"');
          }
        }
        var tx = new IDBTransaction(this, list, mode || 'readonly');

        /* A transaction commits when it goes inactive, whether or not
         * anything was ever asked of it -- so one that queues no requests
         * still fires `complete`. Only _queue() started the run, so an empty
         * transaction simply sat there: a caller whose promise resolves from
         * `oncomplete` (which is how a readwrite transaction is awaited --
         * there is no last request to hang it off) waited for an event that
         * was never coming. web.telegram.org/k logs that as "transaction not
         * finished" ten seconds later, once per account.
         *
         * A TIMER, not tick(): tick() is the microtask queue, and committing
         * from it lands in the middle of the current task rather than at the
         * end of it. Anything that creates a transaction and issues its
         * first request from a later microtask -- which is every promise
         * wrapper around IDB, `idb` included, and so telegram-tt's whole
         * storage layer -- then found the transaction already finished and
         * its request rejected with TransactionInactiveError. That is a
         * rejection nobody catches, so the client sat on its loading spinner
         * with nothing in the log. The timeout runs after the microtask
         * queue has drained, which is where the spec deactivates a
         * transaction, so a request made anywhere in this task still wins. */
        nsSetTimeout(function () {
          if (!tx._running && !tx._finished) {
            tx._running = true;
            tx._run();
          }
        }, 0);

        return tx;
      };

      IDBDatabase.prototype.createObjectStore = function (name, opts) {
        var tx = this._upgradeTransaction;

        if (!tx) {
          throw idbError('InvalidStateError',
                         'createObjectStore requires a versionchange '
                         + 'transaction');
        }
        if (this._data.stores[name]) {
          throw idbError('ConstraintError',
                         'an object store named "' + name + '" exists');
        }
        opts = opts || {};
        this._data.stores[name] = {
          keyPath: (opts.keyPath === undefined) ? null : opts.keyPath,
          autoIncrement: !!opts.autoIncrement,
          nextKey: 1,
          records: [],
          indexes: {}
        };
        tx._names.push(name);
        tx.objectStoreNames = tx._names.slice();
        tx.objectStoreNames.contains = function (n) {
          return this.indexOf(n) >= 0;
        };
        tx._dirty = true;

        return new IDBObjectStore(tx, name, this._data.stores[name]);
      };

      IDBDatabase.prototype.deleteObjectStore = function (name) {
        var tx = this._upgradeTransaction;

        if (!tx) {
          throw idbError('InvalidStateError',
                         'deleteObjectStore requires a versionchange '
                         + 'transaction');
        }
        if (!this._data.stores[name]) {
          throw idbError('NotFoundError',
                         'no object store named "' + name + '"');
        }
        delete this._data.stores[name];
        tx._dirty = true;
      };

      IDBDatabase.prototype.close = function () {
        this._closed = true;
      };

      /* ---- IDBFactory ---- */

      function IDBFactory() { }

      IDBFactory.prototype.cmp = function (a, b) {
        if (!validKey(a) || !validKey(b)) {
          throw idbError('DataError', 'invalid key');
        }
        return cmpKeys(a, b);
      };

      IDBFactory.prototype.databases = function () {
        var s = storage();
        var names = s ? (decode(s.getItem(DB_INDEX_KEY)) || []) : [];
        var out = [];

        for (var i = 0; i < names.length; i++) {
          var d = loadDB(names[i]);
          if (d) { out.push({ name: names[i], version: d.version }); }
        }

        return global.Promise
          ? global.Promise.resolve(out)
          : { then: function (f) { f(out); return this; } };
      };

      IDBFactory.prototype.open = function (name, version) {
        var req = new IDBOpenDBRequest(null, null);

        name = String(name);

        if (version !== undefined) {
          version = Math.floor(version);
          if (!(version >= 1)) {
            throw idbError('TypeError', 'version must be at least 1');
          }
        }

        tick(function () {
          var data = loadDB(name);
          var fresh = false;
          var db, tx;

          if (!data) {
            data = { version: 0, stores: {} };
            fresh = true;
          }

          if (version === undefined) {
            version = fresh ? 1 : data.version;
          }

          if (version < data.version) {
            failRequest(req, idbError('VersionError',
                                      'the stored database is newer'));
            return;
          }

          db = new IDBDatabase(name, data);

          if (version > data.version) {
            var oldVersion = data.version;

            data.version = version;

            /* The upgrade runs inside a versionchange transaction, and the
             * handler is entitled to queue ordinary requests on it -- which
             * is how "create the store, then seed it" is written. */
            tx = new IDBTransaction(db, Object.keys(data.stores),
                                    'versionchange');
            tx._dirty = true;
            db._upgradeTransaction = tx;
            req.transaction = tx;
            req.result = db;
            req.readyState = 'done';

            tx.addEventListener('complete', function () {
              db._upgradeTransaction = null;
              req.transaction = null;
              succeed(req, db);
            });
            tx.addEventListener('abort', function () {
              db._upgradeTransaction = null;
              req.transaction = null;
              failRequest(req, tx.error ||
                          idbError('AbortError', 'upgrade aborted'));
            });

            req.dispatchEvent(makeEvent('upgradeneeded', {
              target: req,
              oldVersion: oldVersion,
              newVersion: version
            }));

            /* Nothing queued during the handler: commit straight away, so
             * an upgrade that only creates stores still completes. */
            if (!tx._running) {
              tx._running = true;
              tick(function () { tx._run(); });
            }
            return;
          }

          succeed(req, db);
        });

        return req;
      };

      IDBFactory.prototype.deleteDatabase = function (name) {
        var req = new IDBOpenDBRequest(null, null);

        tick(function () {
          var s = storage();
          var old = loadDB(name);

          if (s) {
            try { s.removeItem(DB_PREFIX + name); } catch (e) { }
          }
          forgetName(name);

          req.result = undefined;
          req.readyState = 'done';
          req.dispatchEvent(makeEvent('success', {
            target: req,
            oldVersion: old ? old.version : 0,
            newVersion: null
          }));
        });

        return req;
      };

      def('indexedDB', new IDBFactory());
      def('IDBFactory', IDBFactory);
      def('IDBKeyRange', IDBKeyRange);
      def('IDBRequest', IDBRequest);
      def('IDBOpenDBRequest', IDBOpenDBRequest);
      def('IDBDatabase', IDBDatabase);
      def('IDBTransaction', IDBTransaction);
      def('IDBObjectStore', IDBObjectStore);
      def('IDBIndex', IDBIndex);
      def('IDBCursor', IDBCursor);
      def('IDBCursorWithValue', IDBCursor);
    }());
  }
})
