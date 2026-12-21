/* ---- TextEncoderStream / TextDecoderStream ------------------------ *
 *
 * The streaming halves of the encoding API, built on the TransformStream
 * above. chatgpt.com reaches for TextEncoderStream at the top of an
 * inline script, so its absence threw a ReferenceError before anything
 * else in that script ran.
 *
 * Streaming is the whole of the difference from TextEncoder/TextDecoder:
 * a chunk boundary may fall in the middle of a surrogate pair (encoding)
 * or of a multi-byte sequence (decoding), and the split half has to be
 * carried over to the next chunk rather than replaced there and then.
 * Only what is still held when the stream *ends* is truly malformed, and
 * only then becomes U+FFFD.
 */
(function (global, nsk) {
  "use strict";
  var decodeUtf8 = nsk.decodeUtf8, def = nsk.def, encodeUtf8 = nsk.encodeUtf8,
      toByteArray = nsk.toByteArray;

  if (!global.TextEncoderStream &&
      typeof global.TransformStream === 'function') {
    /* Both of these are a GenericTransformStream: the two ends live on an
     * inner TransformStream and are republished through getters. */
    function encStreamInit(self, transformer) {
      var ts = new global.TransformStream(transformer);

      self._readable = ts.readable;
      self._writable = ts.writable;
    }

    function encStreamEnds(ctor) {
      Object.defineProperty(ctor.prototype, 'readable', {
        configurable: true, enumerable: true,
        get: function () { return this._readable; }
      });
      Object.defineProperty(ctor.prototype, 'writable', {
        configurable: true, enumerable: true,
        get: function () { return this._writable; }
      });
    }

    function TextEncoderStreamImpl() {
      var high = '';		/* a lone high surrogate held over */

      encStreamInit(this, {
        transform: function (chunk, controller) {
          var s = high + String(chunk === undefined ? '' : chunk);
          var last = s.length ? s.charCodeAt(s.length - 1) : 0;

          high = '';
          if (last >= 0xD800 && last <= 0xDBFF) {
            /* Its pair may be the first character of the next chunk. */
            high = s.charAt(s.length - 1);
            s = s.substring(0, s.length - 1);
          }
          if (s.length) {
            controller.enqueue(encodeUtf8(s));
          }
        },
        flush: function (controller) {
          if (high) {
            /* Nothing paired it: the codec emits U+FFFD for it. */
            controller.enqueue(encodeUtf8(high));
            high = '';
          }
        }
      });
    }

    Object.defineProperty(TextEncoderStreamImpl.prototype, 'encoding', {
      configurable: true, enumerable: true,
      get: function () { return 'utf-8'; }
    });
    encStreamEnds(TextEncoderStreamImpl);

    /* How many bytes at the end of \a bytes begin a sequence that has not
     * arrived in full. A UTF-8 sequence is at most four bytes, so at most
     * the last three of them can be waiting on more. */
    function utf8TailLen(bytes) {
      var n = bytes.length;
      var back = 1;

      while (back <= 3 && back <= n) {
        var b = bytes[n - back] & 0xFF;

        if (b < 0x80) {
          return 0;		/* ASCII: the tail is complete */
        }
        if (b >= 0xC0) {
          var needed = (b >= 0xF0) ? 4 : (b >= 0xE0) ? 3 : 2;

          return (back < needed) ? back : 0;
        }
        back++;			/* continuation byte: keep walking back */
      }
      /* Three continuations with no lead byte behind them is malformed,
       * not incomplete -- decode it now and let it become U+FFFD. */
      return 0;
    }

    function TextDecoderStreamImpl(label, options) {
      var name = String(label === undefined ? 'utf-8' : label).toLowerCase();
      var fatal = !!(options && options.fatal);
      var stripBom = !(options && options.ignoreBOM);
      var tail = [];

      this._encoding = (name === 'utf8' || name === 'unicode-1-1-utf-8') ?
                          'utf-8' : name;
      this._fatal = fatal;

      function emit(bytes, controller) {
        var text = decodeUtf8(bytes, fatal);

        /* The BOM is stripped once, from the head of the stream -- not
         * from the head of every chunk, which is what handing each chunk
         * to TextDecoder.decode() would have done. */
        if (stripBom) {
          stripBom = false;
          if (text.charAt(0) === '﻿') {
            text = text.substring(1);
          }
        }
        if (text.length) {
          controller.enqueue(text);
        }
      }

      encStreamInit(this, {
        transform: function (chunk, controller) {
          var bytes = toByteArray(chunk);
          var all = tail.slice();
          var i, hold;

          tail = [];
          for (i = 0; i < bytes.length; i++) {
            all.push(bytes[i] & 0xFF);
          }

          hold = utf8TailLen(all);
          if (hold > 0) {
            tail = all.slice(all.length - hold);
            all = all.slice(0, all.length - hold);
          }
          if (all.length) {
            emit(all, controller);
          }
        },
        flush: function (controller) {
          if (tail.length) {
            /* Truncated at the end of the stream: U+FFFD, or a throw when
             * the decoder was constructed fatal. */
            var pending = tail;

            tail = [];
            emit(pending, controller);
          }
        }
      });
    }

    Object.defineProperty(TextDecoderStreamImpl.prototype, 'encoding', {
      configurable: true, enumerable: true,
      get: function () { return this._encoding; }
    });
    Object.defineProperty(TextDecoderStreamImpl.prototype, 'fatal', {
      configurable: true, enumerable: true,
      get: function () { return this._fatal; }
    });
    encStreamEnds(TextDecoderStreamImpl);

    def('TextEncoderStream', TextEncoderStreamImpl);
    def('TextDecoderStream', TextDecoderStreamImpl);
  }
})
