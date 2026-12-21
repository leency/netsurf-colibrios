/* ---- Blob / File --------------------------------------------------- *
 * A container for bytes plus a MIME type. Nothing here produces one --
 * there is no file picker and no binary XHR response -- but scripts
 * build them to hand to FormData, to fetch bodies and to
 * URL.createObjectURL, and `new Blob(...)` on a missing global is a
 * ReferenceError that takes the whole bundle with it.
 *
 * The parts are kept as a string, which is exact for text and for the
 * DataView/typed-array parts that carry byte values, and is what the
 * consumers above need.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, nsTagAs = nsk.nsTagAs, section = nsk.section;

  if (typeof global.Blob !== 'function') {
    var blobPartToString = function (part) {
      var out, i, view;

      if (part === undefined || part === null) {
        return '';
      }
      if (typeof part === 'string') {
        return part;
      }
      if (part._blobText !== undefined) {	/* another Blob */
        return part._blobText;
      }
      if (typeof ArrayBuffer === 'function' &&
          (part instanceof ArrayBuffer || ArrayBuffer.isView(part))) {
        view = (part instanceof ArrayBuffer) ? new Uint8Array(part) :
                 new Uint8Array(part.buffer, part.byteOffset, part.byteLength);
        /* fromCharCode over subarray chunks, not a += per byte: the
         * one-byte-at-a-time loop was interpreted work proportional to
         * the payload, and speedtest.net wraps its 25 MB upload buffer
         * in `new Blob([buf])` -- which ran for two minutes and was
         * killed by the runaway-script watchdog, three times in a row.
         * apply() caps the argument count well under the engine's
         * limit; the chunks land in an array joined once at the end. */
        {
          var chunks = [];
          var STEP = 8192;

          for (i = 0; i < view.length; i += STEP) {
            chunks.push(String.fromCharCode.apply(
              null, view.subarray(i, Math.min(i + STEP, view.length))));
          }
          return chunks.join('');
        }
      }
      return String(part);
    };

    var BlobImpl = function Blob(parts, options) {
      var text = '';
      var i;

      /* Built from bytes (an ArrayBuffer, a view, or a Blob that was)?
       * Then _blobText is a byte string -- one char per byte, any value
       * 0..255 -- and it must travel to the native send() through a
       * binary-safe channel: the plain string path keeps a NUL-terminated
       * char* and re-encodes every char above 0x7f as two. A Blob of
       * strings is text and goes the text way, UTF-8 as it always did.
       * A flag from provenance, not a scan: the scan was tried
       * (/[^\x01-\x7f]/ over the string in send()) and cost 2 s per
       * 25 MB in the guest -- speedtest.net's four upload sends then ate
       * the whole 15 s stage in JS and the upload read 0. */
      var bytes = false;

      if (parts !== undefined && parts !== null) {
        for (i = 0; i < parts.length; i++) {
          text += blobPartToString(parts[i]);
          if (parts[i] !== null && typeof parts[i] === 'object' &&
              (parts[i]._nsBytes === true ||
               (typeof ArrayBuffer === 'function' &&
                (parts[i] instanceof ArrayBuffer ||
                 ArrayBuffer.isView(parts[i]))))) {
            bytes = true;
          }
        }
      }
      Object.defineProperty(this, '_nsBytes',
                            { value: bytes, writable: true,
                              configurable: true });
      /* Not enumerable, because a real Blob has none of its state in own
       * enumerable properties: JSON.stringify(blob) is "{}" in a browser.
       * Ours held the bytes in plain sight, and compressor.io's uploader
       * -- which posts the picked file as the raw XHR body -- did not
       * recognise our File as a File (see the toStringTag below), so it
       * JSON.stringify()d it instead. That inlined the whole PNG, escape
       * by escape, into a JSON envelope and the server answered 500. */
      Object.defineProperty(this, '_blobText',
                            { value: text, writable: true,
                              configurable: true });
      this.size = text.length;
      this.type = (options && options.type) ?
                    String(options.type).toLowerCase() : '';
    };

    BlobImpl.prototype.slice = function (start, end, contentType) {
      var sliced = new BlobImpl([this._blobText.slice(
        start === undefined ? 0 : start,
        end === undefined ? this._blobText.length : end)]);

      sliced._nsBytes = this._nsBytes;
      sliced.type = contentType === undefined ? '' :
                      String(contentType).toLowerCase();
      return sliced;
    };
    BlobImpl.prototype.text = function () {
      var text = this._blobText;
      return new global.Promise(function (resolve) { resolve(text); });
    };
    BlobImpl.prototype.arrayBuffer = function () {
      var text = this._blobText;
      return new global.Promise(function (resolve) {
        var buf = new ArrayBuffer(text.length);
        var view = new Uint8Array(buf);
        var i;

        for (i = 0; i < text.length; i++) {
          view[i] = text.charCodeAt(i) & 0xff;
        }
        resolve(buf);
      });
    };
    /* blob.stream() -- the same single-chunk ReadableStream Response.body
     * hands out, for the same reason: the bytes are already in memory, so
     * there is nothing to deliver in pieces. Upload and hashing libraries
     * take this branch whenever it exists and fall back to .arrayBuffer()
     * when it does not, but they call it unguarded once `stream` is on the
     * prototype in their target list -- "Blob.stream is not a function"
     * came out as an unhandled rejection three times over the sweep. */
    BlobImpl.prototype.stream = function () {
      var text = this._blobText;
      var bytes = new Uint8Array(text.length);
      var i;

      for (i = 0; i < text.length; i++) {
        bytes[i] = text.charCodeAt(i) & 0xff;
      }

      if (typeof global.ReadableStream !== 'function') {
        throw new TypeError('Blob.stream needs ReadableStream');
      }

      return new global.ReadableStream({
        start: function (c) {
          if (bytes.length > 0) {
            c.enqueue(bytes);
          }
          c.close();
        }
      });
    };

    def('Blob', BlobImpl);

    /* A File is a Blob with a name and a modification time. */
    if (typeof global.File !== 'function') {
      var FileImpl = function File(parts, name, options) {
        BlobImpl.call(this, parts, options);
        this.name = name === undefined ? '' : String(name);
        this.lastModified = (options && options.lastModified !== undefined) ?
                              Number(options.lastModified) : +new Date();
      };

      FileImpl.prototype = Object.create(BlobImpl.prototype);
      FileImpl.prototype.constructor = FileImpl;
      def('File', FileImpl);
    }

    /* `Object.prototype.toString.call(blob)` is how a library asks what it
     * has been handed -- axios, and every request layer built on the same
     * kindOf() idiom, decides whether to pass a body through untouched or
     * to JSON.stringify it on exactly this. Without the tag ours answered
     * "[object Object]" and a picked file went out as JSON. `instanceof`
     * alone is not enough: a bundle that captured its own reference, or one
     * checking a cross-realm value, never uses it. */
    if (typeof global.Symbol === 'function' && global.Symbol.toStringTag) {
      nsTagAs(global.Blob, 'Blob');
      nsTagAs(global.File, 'File');
    }

    /* createObjectURL: the blob's bytes as a data: URL rather than an
     * opaque blob: one. Deviation, and a deliberate one -- a data: URL
     * is a URL this browser can actually load, so an <img>, a
     * stylesheet or an <a download> built this way works, where a blob:
     * URL with no store behind it would 404. The consequence is that
     * revokeObjectURL cannot invalidate an already-handed-out URL, so it
     * is a no-op, and the URL does not stay same-origin.
     */
    section(function () {
      if (typeof global.URL !== 'function' ||
          typeof global.URL.createObjectURL === 'function') {
        return;
      }
      global.URL.createObjectURL = function (blob) {
        var type = (blob && blob.type) || 'application/octet-stream';
        var text = (blob && blob._blobText) || '';

        /* Not one of ours, but it carries its bytes: the native
         * canvas.toBlob() object, an ArrayBuffer, a typed array. Reading
         * only _blobText turned those into an empty data: URL. */
        if (text === '' && blob && typeof ArrayBuffer === 'function') {
          var bytes = (blob instanceof ArrayBuffer ||
                       ArrayBuffer.isView(blob)) ? blob : blob.buffer;

          if (bytes !== undefined && bytes !== null &&
              (bytes instanceof ArrayBuffer || ArrayBuffer.isView(bytes))) {
            text = blobPartToString(bytes);
          }
        }

        if (typeof global.btoa === 'function') {
          try {
            return 'data:' + type + ';base64,' + global.btoa(text);
          } catch (e) { }
        }
        return 'data:' + type + ',' + encodeURIComponent(text);
      };
      global.URL.revokeObjectURL = function () { };
    });
  }
})
