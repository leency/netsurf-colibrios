/* ---- canvas.toBlob() gives a real Blob ------------------------------ *
 * The method itself is implemented in C, where there is no Blob type to
 * build: it hands its callback a plain {buffer, size, type} object, the
 * buffer being a Uint8Array of the encoded PNG. But every consumer of a
 * blob in this port reads the polyfill Blob's own byte string, so that
 * object looked EMPTY to all of them -- `URL.createObjectURL(blob)` on a
 * canvas PNG produced `data:image/png;base64,` and "save this picture"
 * wrote a zero-byte file.
 *
 * Wrapping here rather than fixing each consumer: the callback should
 * receive something that is a Blob by every test a page can make, so
 * `instanceof`, `.text()`, `.arrayBuffer()`, `.slice()` and FileReader
 * all work too. `.buffer` stays on it for the XHR path that reads the
 * typed array directly.
 */
(function (global, nsk) {
  "use strict";

  var proto = global.HTMLCanvasElement && global.HTMLCanvasElement.prototype;
  var native;

  if (!proto || typeof proto.toBlob !== 'function' ||
      typeof global.Blob !== 'function') {
    return;
  }
  native = proto.toBlob;

  proto.toBlob = function (callback, type, quality) {
    var args;

    if (typeof callback !== 'function') {
      return native.apply(this, arguments);
    }
    args = [function (raw) {
      var blob = raw;

      if (raw && !(raw instanceof global.Blob) && raw.buffer) {
        blob = new global.Blob([raw.buffer], { type: raw.type });
        blob.buffer = raw.buffer;
      }
      callback(blob);
    }];

    if (type !== undefined) { args.push(type); }
    if (quality !== undefined) { args.push(quality); }

    return native.apply(this, args);
  };
})
