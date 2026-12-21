/* ---- structuredClone ------------------------------------------------- *
 *
 * A deep copy with the structured clone algorithm's rules rather than
 * JSON's: cycles survive, Date/RegExp/Map/Set/typed arrays keep their
 * types, and anything that cannot be cloned throws DataCloneError instead
 * of being silently dropped. That difference is the whole reason pages
 * call it -- `JSON.parse(JSON.stringify(x))` is the workaround it replaced,
 * and code that has moved on uses this for config objects, undo stacks and
 * state snapshots.
 *
 * No transfer list: there is nothing to detach to, since there are no
 * workers here. A `transfer` option is accepted and ignored rather than
 * refused, because refusing would break callers whose transfer is an
 * optimisation rather than a requirement.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  if (typeof global.structuredClone === 'function') { return; }

  function dataCloneError(what) {
    var e;

    if (typeof global.DOMException === 'function') {
      try {
        return new global.DOMException(what + ' could not be cloned.',
                                       'DataCloneError');
      } catch (ignored) { }
    }
    e = new Error(what + ' could not be cloned.');
    e.name = 'DataCloneError';
    return e;
  }

  function typedArrayCtor(value) {
    var names = ['Int8Array', 'Uint8Array', 'Uint8ClampedArray',
                 'Int16Array', 'Uint16Array', 'Int32Array', 'Uint32Array',
                 'Float32Array', 'Float64Array'];
    var i, C;

    for (i = 0; i < names.length; i++) {
      C = global[names[i]];
      if (typeof C === 'function' && value instanceof C) { return C; }
    }
    return null;
  }

  function clone(value, seen) {
    var out, i, k, C, src, dst;

    if (value === null || typeof value !== 'object') {
      if (typeof value === 'function') {
        throw dataCloneError('A function');
      }
      if (typeof value === 'symbol') {
        throw dataCloneError('A symbol');
      }
      return value;
    }

    /* Cycles and shared references both: the same input object must come
     * out as the same output object, or a graph turns into a tree (and a
     * cycle into a stack overflow). */
    out = seen.get(value);
    if (out !== undefined) { return out; }

    if (value instanceof Date) {
      out = new Date(value.getTime());
      seen.set(value, out);
      return out;
    }

    if (value instanceof RegExp) {
      out = new RegExp(value.source, value.flags !== undefined ?
                       value.flags :
                       (value.global ? 'g' : '') +
                       (value.ignoreCase ? 'i' : '') +
                       (value.multiline ? 'm' : ''));
      seen.set(value, out);
      return out;
    }

    if (typeof ArrayBuffer === 'function' && value instanceof ArrayBuffer) {
      out = new ArrayBuffer(value.byteLength);
      src = new Uint8Array(value);
      dst = new Uint8Array(out);
      for (i = 0; i < src.length; i++) { dst[i] = src[i]; }
      seen.set(value, out);
      return out;
    }

    C = typedArrayCtor(value);
    if (C !== null) {
      out = new C(value.length);
      for (i = 0; i < value.length; i++) { out[i] = value[i]; }
      seen.set(value, out);
      return out;
    }

    if (typeof global.DataView === 'function' &&
        value instanceof global.DataView) {
      out = new global.DataView(clone(value.buffer, seen),
                                value.byteOffset, value.byteLength);
      seen.set(value, out);
      return out;
    }

    if (typeof global.Map === 'function' && value instanceof global.Map) {
      out = new global.Map();
      seen.set(value, out);
      value.forEach(function (v, mk) {
        out.set(clone(mk, seen), clone(v, seen));
      });
      return out;
    }

    if (typeof global.Set === 'function' && value instanceof global.Set) {
      out = new global.Set();
      seen.set(value, out);
      value.forEach(function (v) { out.add(clone(v, seen)); });
      return out;
    }

    if (Array.isArray(value)) {
      out = new Array(value.length);
      seen.set(value, out);
      for (i = 0; i < value.length; i++) {
        if (i in value) { out[i] = clone(value[i], seen); }
      }
      return out;
    }

    if (value instanceof Error) {
      out = new value.constructor(value.message);
      seen.set(value, out);
      out.name = value.name;
      if (value.stack !== undefined) { out.stack = value.stack; }
      return out;
    }

    /* Blob and File are cloneable per spec, and the clone is a Blob --
     * not the plain object the generic copy below would make. They used
     * to fall through to it and come out right by accident, because the
     * bytes sat in an own enumerable property; they are hidden now (a
     * JSON.stringify of a File was posting whole uploads as JSON), so the
     * copy has to be deliberate. */
    if (typeof global.Blob === 'function' && value instanceof global.Blob) {
      out = new global.Blob([value._blobText], { type: value.type });
      if (typeof global.File === 'function' &&
          value instanceof global.File) {
        out = new global.File([value._blobText], value.name,
                              { type: value.type,
                                lastModified: value.lastModified });
      }
      seen.set(value, out);
      return out;
    }

    /* A DOM node is the classic DataCloneError, and saying so beats
     * handing back a half-copied object that fails later. */
    if (typeof global.Node === 'function' && value instanceof global.Node) {
      throw dataCloneError('A DOM node');
    }
    if (typeof global.Window === 'function' &&
        value instanceof global.Window) {
      throw dataCloneError('A Window');
    }

    /* Plain object, or anything else made of own enumerable properties.
     * The prototype is deliberately not carried over: the clone algorithm
     * produces a plain object, and class identity does not survive a real
     * postMessage either. */
    out = {};
    seen.set(value, out);
    for (k in value) {
      if (Object.prototype.hasOwnProperty.call(value, k)) {
        out[k] = clone(value[k], seen);
      }
    }
    return out;
  }

  def('structuredClone', function structuredClone(value) {
    return clone(value, new global.Map());
  });
})
