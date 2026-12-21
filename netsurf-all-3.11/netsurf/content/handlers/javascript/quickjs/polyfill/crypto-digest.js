/* ---- crypto.subtle.digest ------------------------------------------ *
 * The binding hashes synchronously and hands back a Uint8Array, because
 * hashing a buffer in memory cannot block and there is nothing to defer.
 * The spec says digest() resolves a Promise with an ArrayBuffer, and
 * scripts written against it call .then() or await the result and then
 * read .byteLength or wrap it in a view -- so the shape is corrected
 * here rather than faked in C, where there is no promise to build one
 * from.
 *
 * Wrapped on the prototype: crypto.subtle memoises its object, so
 * patching the instance would be equivalent, but the prototype is where
 * a script looking for a native method looks.
 */
(function (global, nsk) {
  "use strict";

  var subtle = global.crypto && global.crypto.subtle;
  var proto, raw, wrapped;

  if (!subtle || typeof subtle.digest !== 'function' ||
      typeof global.Promise !== 'function') {
    return;
  }

  proto = Object.getPrototypeOf(subtle) || subtle;
  raw = proto.digest;
  if (typeof raw !== 'function' || raw.nsPromised) {
    return;
  }

  wrapped = function digest(algorithm, data) {
    var self = this;
    var args = arguments;

    return new global.Promise(function (resolve, reject) {
      var view;

      /* A bad algorithm or a detached buffer is a rejection, not a
       * throw: the spec puts every digest() failure in the promise. */
      try {
        view = raw.apply(self, args);
      } catch (e) {
        reject(e);
        return;
      }
      resolve(view.buffer);
    });
  };
  wrapped.nsPromised = true;

  try {
    proto.digest = wrapped;
  } catch (e) { }
})
