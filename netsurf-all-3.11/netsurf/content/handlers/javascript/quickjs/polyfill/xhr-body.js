/* ---- XHR body serialisation ---------------------------------------- *
 * The native send() stringifies whatever it is given, so a FormData or a
 * URLSearchParams would go out as "[object Object]" with no Content-Type
 * -- a 400 from anything that parses its request bodies.  Do the
 * conversion here, and pick the Content-Type to match.
 *
 * Author headers are buffered rather than passed straight through: when
 * we supply the Content-Type we must be the only one to, and the native
 * binding has no way to remove a header once set.
 */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn, fdBoundary = nsk.fdBoundary,
      fdIsFormData = nsk.fdIsFormData, fdMultipart = nsk.fdMultipart,
      fdNativeParts = nsk.fdNativeParts, fdUrlEncoded = nsk.fdUrlEncoded,
      whyUnwritable = nsk.whyUnwritable;

  if (typeof global.XMLHttpRequest !== 'function') {
    return;
  }
  var xhrProto = global.XMLHttpRequest.prototype;

  if (xhrProto === undefined || xhrProto === null) {
    return;
  }

  var nativeOpen = xhrProto.open;
  var nativeSetHeader = xhrProto.setRequestHeader;
  var nativeSend = xhrProto.send;

  if (nativeOpen && nativeSetHeader && nativeSend && !xhrProto._nsBodyFixup) {
    defOn(xhrProto, '_nsBodyFixup', true);

    if (!defOn(xhrProto, 'open', function () {
          this._nsHeaders = [];
          return nativeOpen.apply(this, arguments);
        })) {
      /* Without open() the header buffer is never armed, so leave send()
       * alone too rather than half-install the fixup. */
      throw new TypeError('XMLHttpRequest.prototype.open is read-only: ' +
                          whyUnwritable(xhrProto, 'open'));
    }

    defOn(xhrProto, 'setRequestHeader', function (name, value) {
      if (!this._nsHeaders) {
        /* setRequestHeader() before open() is an error the native side
         * reports; let it. */
        return nativeSetHeader.call(this, name, value);
      }
      this._nsHeaders.push([String(name), String(value)]);
    });

    /* An ArrayBuffer, a typed array or a DataView as a Uint8Array over the
     * same bytes, or null for anything else. */
    function nsBodyBytes(body) {
      if (body === null || body === undefined || typeof body !== 'object') {
        return null;
      }
      if (typeof ArrayBuffer === 'function') {
        if (body instanceof ArrayBuffer) {
          return new Uint8Array(body);
        }
        if (typeof ArrayBuffer.isView === 'function' &&
            ArrayBuffer.isView(body) && body.buffer) {
          return new Uint8Array(body.buffer, body.byteOffset,
                                body.byteLength);
        }
      }
      return null;
    }

    /* A Uint8Array as a byte string (one char per byte), chunked
     * fromCharCode.apply: native speed, no per-byte interpreter loop.
     * The native send() turns it back into bytes (__nsRawLatin1). */
    function nsLatin1(u8) {
      var chunks = [];
      var STEP = 8192;
      var i;

      for (i = 0; i < u8.length; i += STEP) {
        chunks.push(String.fromCharCode.apply(
          null, u8.subarray(i, Math.min(i + STEP, u8.length))));
      }
      return chunks.join('');
    }

    defOn(xhrProto, 'send', function (body) {
      var headers = this._nsHeaders || [];
      var ctype = null;
      var nativeParts;
      var i;

      for (i = 0; i < headers.length; i++) {
        if (headers[i][0].toLowerCase() === 'content-type') {
          ctype = headers[i][1];
        }
      }

      var bodyBytes = nsBodyBytes(body);

      if (bodyBytes !== null) {
        /* Binary body: hand the bytes to the native side base64'd. No
         * Content-Type is implied -- an ArrayBuffer has no type, and the
         * caller's own header, if any, is replayed below. */
        body = { __nsRawLatin1: nsLatin1(bodyBytes) };
      } else if (fdIsFormData(body)) {
        if (ctype !== null && ctype.indexOf('urlencoded') >= 0) {
          body = fdUrlEncoded(body);
        } else if ((nativeParts = fdNativeParts(body)) !== null) {
          /* At least one part is a file on disk. Hand the entry list to
           * the native side, which builds the body in the fetcher and
           * streams the file straight off the filesystem: a multipart
           * body assembled here would have to survive being read back as
           * a JS string, and every byte above 0x7f comes back as two.
           * The boundary -- and so the Content-Type -- is the encoder's
           * to choose, which is why none is set here. */
          body = { __nsMultipart: nativeParts };
          ctype = null;
        } else {
          var boundary = fdBoundary();
          body = fdMultipart(body, boundary);
          ctype = 'multipart/form-data; boundary=' + boundary;
        }
      } else if (body !== null && body !== undefined &&
                 typeof body === 'object' &&
                 typeof global.URLSearchParams === 'function' &&
                 body instanceof global.URLSearchParams) {
        body = body.toString();
        if (ctype === null) {
          ctype = 'application/x-www-form-urlencoded;charset=UTF-8';
        }
      } else if (body !== null && body !== undefined &&
                 typeof body === 'object' &&
                 typeof body._nsPath === 'string' && body._nsPath !== '') {
        /* A File from input.files posted as the whole body -- no
         * FormData, no multipart, just the bytes with the file's own
         * Content-Type. compressor.io's uploader is this shape.
         *
         * It cannot go the branch below: that reads _blobText, and the
         * native send() stores what it gets in a NUL-terminated char*,
         * so a PNG would be cut at its first zero byte (and the old
         * Duktape string conversion also doubled every byte above 0x7f).
         * Name the path instead and let the fetcher read the file,
         * exactly as the multipart case above does. */
        if (ctype === null && body.type) {
          ctype = body.type;
        }
        body = { __nsRawFile: body._nsPath };
      } else if (body !== null && body !== undefined &&
                 typeof body === 'object' &&
                 typeof body._blobText === 'string') {
        /* A Blob, from the shim above. Same failure as FormData: the
         * native send() would stringify the wrapper to "[object
         * Object]" and post that.  navigator.sendBeacon() is the common
         * way in -- error reporters and bot walls beacon a Blob of JSON
         * -- and the endpoint answers 400 on the mangled body.
         *
         * The Blob's own type is the Content-Type unless the caller set
         * one explicitly, which is what both XHR and sendBeacon specify. */
        if (ctype === null && body.type) {
          ctype = body.type;
        }
        /* Binary content cannot take the string channel either: the
         * native send() keeps a NUL-terminated char* and re-encodes
         * every byte above 0x7f. A Blob over a Uint8Array whose first
         * byte was 0 posted Content-Length: 0 (tests/upstall.html);
         * speedtest.net never noticed because its payload is ASCII.
         * One regex pass finds out; only a binary Blob pays for the
         * byte copy and the base64. */
        if (body._nsBytes === true) {
          body = { __nsRawLatin1: body._blobText };
        } else {
          body = body._blobText;
        }
      }

      for (i = 0; i < headers.length; i++) {
        if (headers[i][0].toLowerCase() === 'content-type') {
          continue;			/* replayed once, below */
        }
        nativeSetHeader.call(this, headers[i][0], headers[i][1]);
      }
      if (ctype !== null) {
        nativeSetHeader.call(this, 'Content-Type', ctype);
      }
      this._nsHeaders = [];

      return nativeSend.call(this, body);
    });
  }
})
