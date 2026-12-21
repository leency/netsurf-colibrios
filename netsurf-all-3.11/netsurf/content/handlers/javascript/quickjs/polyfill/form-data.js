/* ---- FormData ------------------------------------------------------ *
 * There is no native binding for it at all, so any script that does
 * `new FormData(form)` dies on a ReferenceError before it gets as far as
 * sending anything -- which is every AJAX form submit.
 *
 * Two halves: the entry list (this is just an ordered name/value list,
 * the same shape as URLSearchParams) and the serialisation, which XHR
 * has to do because the native send() only understands strings.
 *
 * A File that came from input.files carries `_nsPath`, the file's path on
 * disk.  That is passed through rather than the bytes: the request encoder
 * in the fetcher reads the file itself, so an upload never has to exist as
 * a JS string (which would cost twice the file in heap, and would arrive
 * mangled -- the native send() re-encodes what it is given).
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, formEncode = nsk.formEncode, needsCtor = nsk.needsCtor;

  function fdEntryValue(value, filename) {
    /* Duck-typed Blob/File: nothing here creates one, but a page may hand
     * us something Blob-shaped built by its own shim. */
    if (value !== null && typeof value === 'object' &&
        (typeof value.size === 'number' ||
         typeof value._blobText === 'string' ||
         typeof value._data === 'string')) {
      var out = {
        file: true,
        name: String(filename !== undefined ? filename :
                     (value.name !== undefined ? value.name : 'blob')),
        type: value.type ? String(value.type) : 'application/octet-stream',
        /* Reading _blobText on a File from input.files forces the file into
         * memory, so only ask when there is no path to send instead. */
        data: typeof value._nsPath === 'string' && value._nsPath !== '' ? '' :
              (typeof value._blobText === 'string' ? value._blobText :
               (typeof value._data === 'string' ? value._data : ''))
      };

      if (typeof value._nsPath === 'string' && value._nsPath !== '') {
        out.path = value._nsPath;
        out.size = value.size;
      }
      return out;
    }
    if (filename !== undefined) {
      return { file: true, name: String(filename),
               type: 'application/octet-stream', data: String(value) };
    }
    return String(value);
  }

  function FormData(form) {
    this._pairs = [];

    if (form === undefined || form === null) {
      return;
    }
    if (!form.elements) {
      return;
    }

    var elements = form.elements;

    for (var i = 0; i < elements.length; i++) {
      var el = elements.item ? elements.item(i) : elements[i];

      if (!el || !el.name || el.disabled) {
        continue;
      }

      var tag = String(el.tagName || '').toLowerCase();
      var type = String(el.type || '').toLowerCase();

      if (tag === 'button' || type === 'submit' || type === 'reset' ||
          type === 'button' || type === 'image') {
        continue;			/* only the activated one counts,
					 * and the constructor activates
					 * nothing */
      }
      if ((type === 'checkbox' || type === 'radio') && !el.checked) {
        continue;
      }
      if (type === 'file') {
        /* The picked file, bytes and all, when there is one: `new
         * FormData(form)` is how a page uploads without touching the
         * fields itself, and an empty part there meant every scripted
         * upload posted a filename and no file. */
        var picked = el.files && el.files.length ? el.files[0] : null;

        if (picked) {
          this._pairs.push([String(el.name), fdEntryValue(picked, undefined)]);
          continue;
        }

        /* No file chosen: the empty part a browser still sends.  value is
         * a path or a bare name depending on the platform. */
        var path = String(el.value || '');
        var slash = Math.max(path.lastIndexOf('/'), path.lastIndexOf('\\'));

        this._pairs.push([String(el.name),
                          { file: true,
                            name: slash < 0 ? path : path.substring(slash + 1),
                            type: 'application/octet-stream', data: '' }]);
        continue;
      }
      if (tag === 'select' && el.multiple) {
        var opts = el.options;

        for (var j = 0; opts && j < opts.length; j++) {
          var opt = opts.item ? opts.item(j) : opts[j];

          if (opt && opt.selected && !opt.disabled) {
            this._pairs.push([String(el.name), String(opt.value)]);
          }
        }
        continue;
      }
      this._pairs.push([String(el.name), String(el.value)]);
    }
  }

  FormData.prototype.append = function (name, value, filename) {
    this._pairs.push([String(name), fdEntryValue(value, filename)]);
  };

  FormData.prototype.set = function (name, value, filename) {
    name = String(name);
    var entry = fdEntryValue(value, filename);
    var kept = [];
    var done = false;

    for (var i = 0; i < this._pairs.length; i++) {
      if (this._pairs[i][0] !== name) {
        kept.push(this._pairs[i]);
      } else if (!done) {
        kept.push([name, entry]);
        done = true;
      }
    }
    if (!done) {
      kept.push([name, entry]);
    }
    this._pairs = kept;
  };

  FormData.prototype.get = function (name) {
    name = String(name);
    for (var i = 0; i < this._pairs.length; i++) {
      if (this._pairs[i][0] === name) {
        return this._pairs[i][1];
      }
    }
    return null;
  };

  FormData.prototype.getAll = function (name) {
    name = String(name);
    var out = [];
    for (var i = 0; i < this._pairs.length; i++) {
      if (this._pairs[i][0] === name) {
        out.push(this._pairs[i][1]);
      }
    }
    return out;
  };

  FormData.prototype.has = function (name) {
    return this.get(name) !== null;
  };

  FormData.prototype['delete'] = function (name) {
    name = String(name);
    var kept = [];
    for (var i = 0; i < this._pairs.length; i++) {
      if (this._pairs[i][0] !== name) {
        kept.push(this._pairs[i]);
      }
    }
    this._pairs = kept;
  };

  FormData.prototype.forEach = function (cb, thisArg) {
    for (var i = 0; i < this._pairs.length; i++) {
      cb.call(thisArg, this._pairs[i][1], this._pairs[i][0], this);
    }
  };

  function fdIterator(fd, pick) {
    var index = 0;
    var iter = {
      next: function () {
        if (index < fd._pairs.length) {
          return { value: pick(fd._pairs[index++]), done: false };
        }
        return { value: undefined, done: true };
      }
    };
    if (typeof Symbol === 'function' && Symbol.iterator) {
      iter[Symbol.iterator] = function () { return iter; };
    }
    return iter;
  }

  FormData.prototype.keys = function () {
    return fdIterator(this, function (p) { return p[0]; });
  };
  FormData.prototype.values = function () {
    return fdIterator(this, function (p) { return p[1]; });
  };
  FormData.prototype.entries = function () {
    return fdIterator(this, function (p) { return [p[0], p[1]]; });
  };
  if (typeof Symbol === 'function' && Symbol.iterator) {
    FormData.prototype[Symbol.iterator] = FormData.prototype.entries;
  }

  /* Not the spec's toString (that is "[object FormData]"), but sending a
   * FormData never goes through toString here -- see xhrSerialise. */
  function fdIsFormData(v) {
    if (v === null || typeof v !== 'object') {
      return false;
    }
    if (v instanceof FormData ||
        Object.prototype.toString.call(v) === '[object FormData]') {
      return true;
    }
    /* A page that ships its own FormData (meta.com's Comet does) fails
     * both tests above: instanceof sees a foreign constructor, and the
     * shim never sets a toStringTag. The constructor's own name plus the
     * entry-list API is the strongest signal left -- the API half keeps a
     * same-named unrelated class out of the multipart encoder, and is
     * what fdPairs needs to walk it anyway. */
    var ctor = v.constructor;
    return typeof ctor === 'function' && ctor.name === 'FormData' &&
           typeof v.append === 'function' &&
           (typeof v.forEach === 'function' ||
            typeof v.entries === 'function');
  }

  /* Entry list of a FormData, ours or a page's own. Our instances carry
   * _pairs with the values already normalised; a foreign one is walked
   * through its public API and normalised here instead. */
  function fdPairs(fd) {
    if (fd._pairs) {
      return fd._pairs;
    }

    var pairs = [];

    try {
      if (typeof fd.forEach === 'function') {
        fd.forEach(function (value, name) {
          pairs.push([String(name), fdEntryValue(value, undefined)]);
        });
      } else {
        var iter = fd.entries();

        for (var e = iter.next(); e && !e.done; e = iter.next()) {
          pairs.push([String(e.value[0]),
                      fdEntryValue(e.value[1], undefined)]);
        }
      }
    } catch (err) {
      /* A half-shaped impostor: send what was walked before it broke. */
    }
    return pairs;
  }

  function fdBoundary() {
    var s = '----NetSurfFormBoundary';

    for (var i = 0; i < 16; i++) {
      s += Math.floor(Math.random() * 36).toString(36);
    }
    return s;
  }

  /* multipart/form-data.  Field names and filenames are quoted, with the
   * quote and the CR/LF that would break the framing stripped rather than
   * escaped: RFC 2388's escaping is not interoperable and every browser
   * does some variant of this. */
  function fdMultipart(fd, boundary) {
    var pairs = fdPairs(fd);
    var out = '';

    for (var i = 0; i < pairs.length; i++) {
      var name = fdHeaderSafe(pairs[i][0]);
      var value = pairs[i][1];

      out += '--' + boundary + '\r\n';
      if (value !== null && typeof value === 'object' && value.file) {
        out += 'Content-Disposition: form-data; name="' + name +
               '"; filename="' + fdHeaderSafe(value.name) + '"\r\n';
        out += 'Content-Type: ' + fdHeaderSafe(value.type) + '\r\n\r\n';
        out += value.data + '\r\n';
      } else {
        out += 'Content-Disposition: form-data; name="' + name +
               '"\r\n\r\n';
        out += String(value) + '\r\n';
      }
    }
    return out + '--' + boundary + '--\r\n';
  }

  function fdHeaderSafe(str) {
    return String(str).replace(/["\r\n]/g, '');
  }

  /* The entry list in the shape the native multipart encoder wants, or null
   * if this FormData has nothing that needs it.
   *
   * "Needs it" means a file part that names a path on disk -- a File from
   * input.files.  Those go out by path so the bytes never enter the JS heap
   * (see fdEntryValue).  A FormData of nothing but strings, or one carrying
   * a Blob a script built itself, is left to the string encoder above: it
   * already works, and it keeps the native path down to the one case that
   * cannot be expressed as a JS string.
   */
  function fdNativeParts(fd) {
    var pairs = fdPairs(fd);
    var out = [];
    var wanted = false;
    var i;

    for (i = 0; i < pairs.length; i++) {
      var name = String(pairs[i][0]);
      var v = pairs[i][1];

      if (v !== null && typeof v === 'object' && v.file) {
        if (typeof v.path === 'string' && v.path !== '') {
          wanted = true;
          out.push({ name: name, file: true, filename: String(v.name),
                     path: v.path });
          continue;
        }
        /* An in-memory blob part: the native encoder has no path to read,
         * so this FormData has to go the string way after all. */
        if (v.data !== '') {
          return null;
        }
        out.push({ name: name, file: true, filename: String(v.name),
                   path: '' });
        continue;
      }
      out.push({ name: name, file: false, value: String(v) });
    }

    return wanted ? out : null;
  }

  function fdUrlEncoded(fd) {
    var pairs = fdPairs(fd);
    var out = [];

    for (var i = 0; i < pairs.length; i++) {
      var value = pairs[i][1];

      if (value !== null && typeof value === 'object' && value.file) {
        value = value.name;		/* what a form submit sends */
      }
      out.push(formEncode(pairs[i][0]) + '=' + formEncode(value));
    }
    return out.join('&');
  }

  if (needsCtor('FormData')) {
    def('FormData', FormData);
  } else {
    FormData = global.FormData;
  }

  return { fdBoundary: fdBoundary, fdIsFormData: fdIsFormData,
           fdMultipart: fdMultipart, fdNativeParts: fdNativeParts,
           fdUrlEncoded: fdUrlEncoded };
})
