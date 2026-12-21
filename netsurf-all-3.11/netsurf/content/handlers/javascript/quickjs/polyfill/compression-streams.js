/* ---- CompressionStream / DecompressionStream ---------------------- *
 *
 * The Compression Streams API. Telegram Web A's compatTest.js ANDs
 * fourteen feature checks together and paints a hardcoded "Your browser is
 * not supported" page if any one is false; DecompressionStream was the
 * only one this browser failed, so the whole client stopped at the door
 * with every other check passing.
 *
 * The DEFLATE work is zlib's, reached through the `__nsk_zlib` helper
 * js_newthread() (nsk_zlib_install) parks on the global before the
 * polyfill runs. Picking it up
 * here and deleting the property keeps it off the page's window: it is a
 * build detail, not a web API, and a page that finds it would be relying
 * on something no other browser has.
 *
 * The one departure from the spec's shape is when output appears. A real
 * implementation emits as it goes; this one holds the input and produces
 * everything at flush, because the native side is a whole-buffer call
 * rather than a streaming one. Chunk boundaries are not observable to a
 * caller -- the spec lets an implementation chunk its output however it
 * likes -- so the difference is latency on a stream large enough to care,
 * and nothing on the platform feeds these more than a few MB.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, toByteArray = nsk.toByteArray;

  if (!global.DecompressionStream &&
      typeof global.TransformStream === 'function') {
    var zlibNative = global.__nsk_zlib;

    try { delete global.__nsk_zlib; } catch (e) { }

    if (zlibNative && typeof zlibNative.inflate === 'function') {
      /* "deflate" here is the zlib-wrapped form and "deflate-raw" the bare
       * one, which is the naming the spec settled on and the opposite of
       * what the names suggest. */
      var zlibFormats = { 'deflate': 1, 'deflate-raw': 1, 'gzip': 1 };

      function zlibStreamInit(self, format, decompress) {
        var name = String(format);
        var held = [];			/* chunks, as byte arrays */
        var total = 0;

        if (zlibFormats[name] !== 1) {
          throw new TypeError(
            "Unsupported compression format: '" + name + "'");
        }

        var ts = new global.TransformStream({
          transform: function (chunk) {
            var bytes = toByteArray(chunk);

            if (bytes === undefined || bytes === null ||
                typeof bytes.length !== 'number') {
              throw new TypeError(
                'Can only write BufferSource objects');
            }
            if (bytes.length) {
              held.push(bytes);
              total += bytes.length;
            }
          },

          flush: function (controller) {
            var all = new Uint8Array(total);
            var at = 0;
            var i, out;

            for (i = 0; i < held.length; i++) {
              all.set(held[i], at);
              at += held[i].length;
            }
            held = [];
            total = 0;

            /* A throw here errors the readable end, which is what the
             * spec asks for on malformed input -- the page's read()
             * rejects rather than quietly ending short. */
            out = decompress ? zlibNative.inflate(all, name)
                             : zlibNative.deflate(all, name);

            if (out && out.length) {
              controller.enqueue(out);
            }
          }
        });

        self._readable = ts.readable;
        self._writable = ts.writable;
      }

      function zlibStreamEnds(ctor) {
        Object.defineProperty(ctor.prototype, 'readable', {
          configurable: true, enumerable: true,
          get: function () { return this._readable; }
        });
        Object.defineProperty(ctor.prototype, 'writable', {
          configurable: true, enumerable: true,
          get: function () { return this._writable; }
        });
      }

      function CompressionStreamImpl(format) {
        zlibStreamInit(this, format, false);
      }
      zlibStreamEnds(CompressionStreamImpl);

      function DecompressionStreamImpl(format) {
        zlibStreamInit(this, format, true);
      }
      zlibStreamEnds(DecompressionStreamImpl);

      def('CompressionStream', CompressionStreamImpl);
      def('DecompressionStream', DecompressionStreamImpl);
    }
  }
})
