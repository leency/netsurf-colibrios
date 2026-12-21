/* ---- HTMLImageElement.decode --------------------------------------- *
 * The binding can only answer for an image that has already settled --
 * there is no event wiring down there -- so an image still in flight came
 * back resolved, and every caller drew from a bitmap that had not arrived.
 * Google Maps hands each tile to an Image as a data: URL and draws the
 * moment decode() settles; the fetch finished a dozen log lines later, so
 * the map painted a flat wash of its background colour.
 *
 * Here the pending case waits for the same load/error events `onload`
 * uses. The settled cases still go through the native method, which is
 * where "did it fail" is actually known.
 */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn;

  var proto = global.HTMLImageElement && global.HTMLImageElement.prototype;
  var native;

  if (!proto || typeof proto.decode !== 'function' ||
      typeof global.Promise !== 'function') {
    return;
  }
  native = proto.decode;

  defOn(proto, 'decode', function () {
    var img = this;

    if (img.complete) {
      return native.call(img);
    }

    return new global.Promise(function (resolve, reject) {
      function done() {
        img.removeEventListener('load', onload);
        img.removeEventListener('error', onerror);
      }
      function onload() {
        done();
        resolve(undefined);
      }
      function onerror() {
        var e = new Error('The image could not be decoded.');

        e.name = 'EncodingError';
        done();
        reject(e);
      }

      img.addEventListener('load', onload);
      img.addEventListener('error', onerror);
    });
  });
})
