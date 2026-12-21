/* ---- FileReader ----------------------------------------------------- *
 *
 * Reads a Blob or File asynchronously. The bytes are already sitting in the
 * Blob as a latin-1 string, so there is nothing to wait for -- but the API
 * is defined as asynchronous and pages are written against that: they set
 * onload and return, and code that ran the callback synchronously would
 * fire it before the assignment. So every read defers by a timer, which is
 * also what makes abort() and readyState observable at all.
 *
 * This is only as useful as what can produce a Blob, and today that is
 * script itself, fetch/XHR bodies and canvas.toDataURL -- there is no file
 * picker behind <input type=file>. Worth having anyway: the "read the blob
 * I just built" path is the common one in bundles, and a missing global is
 * a ReferenceError that stops the bundle rather than the feature.
 */
(function (global, nsk) {
  "use strict";
  var NSEventTarget = nsk.NSEventTarget, def = nsk.def;

  if (typeof global.FileReader === 'function') { return; }

  var EMPTY = 0, LOADING = 1, DONE = 2;

  function blobBytes(blob) {
    if (blob === undefined || blob === null) { return ''; }
    if (typeof blob._blobText === 'string') { return blob._blobText; }
    /* A native Blob from somewhere else, or a bare string. */
    return String(blob);
  }

  function FileReader() {
    NSEventTarget.call(this);
    this.readyState = EMPTY;
    this.result = null;
    this.error = null;
    this.onload = null;
    this.onloadend = null;
    this.onloadstart = null;
    this.onprogress = null;
    this.onerror = null;
    this.onabort = null;
    this._timer = null;
  }

  FileReader.prototype = Object.create(NSEventTarget.prototype);
  FileReader.prototype.constructor = FileReader;

  FileReader.EMPTY = FileReader.prototype.EMPTY = EMPTY;
  FileReader.LOADING = FileReader.prototype.LOADING = LOADING;
  FileReader.DONE = FileReader.prototype.DONE = DONE;

  function start(reader, blob, convert) {
    var bytes = blobBytes(blob);

    if (reader.readyState === LOADING) {
      throw new TypeError('InvalidStateError: read already in progress');
    }

    reader.readyState = LOADING;
    reader.result = null;
    reader.error = null;

    reader.dispatchEvent(NSEventTarget.event('loadstart', {
      lengthComputable: true, loaded: 0, total: bytes.length
    }));

    reader._timer = global.setTimeout(function () {
      reader._timer = null;
      if (reader.readyState !== LOADING) { return; }	/* aborted */

      try {
        reader.result = convert(bytes, blob);
      } catch (e) {
        reader.readyState = DONE;
        reader.error = e;
        reader.dispatchEvent(NSEventTarget.event('error'));
        reader.dispatchEvent(NSEventTarget.event('loadend'));
        return;
      }

      reader.readyState = DONE;
      reader.dispatchEvent(NSEventTarget.event('progress', {
        lengthComputable: true, loaded: bytes.length, total: bytes.length
      }));
      reader.dispatchEvent(NSEventTarget.event('load', {
        lengthComputable: true, loaded: bytes.length, total: bytes.length
      }));
      reader.dispatchEvent(NSEventTarget.event('loadend'));
    }, 0);
  }

  /* The bytes are latin-1 code units; UTF-8 text has to be decoded or
   * every non-ASCII character comes back mojibake. */
  function decodeText(bytes, encoding) {
    if (typeof global.TextDecoder === 'function') {
      try {
        var view = new Uint8Array(bytes.length);
        var i;

        for (i = 0; i < bytes.length; i++) {
          view[i] = bytes.charCodeAt(i) & 0xff;
        }
        return new global.TextDecoder(encoding || 'utf-8').decode(view);
      } catch (e) { }
    }
    return bytes;
  }

  FileReader.prototype.readAsText = function (blob, encoding) {
    start(this, blob, function (bytes) {
      return decodeText(bytes, encoding);
    });
  };

  FileReader.prototype.readAsBinaryString = function (blob) {
    start(this, blob, function (bytes) { return bytes; });
  };

  FileReader.prototype.readAsArrayBuffer = function (blob) {
    start(this, blob, function (bytes) {
      var buf = new ArrayBuffer(bytes.length);
      var view = new Uint8Array(buf);
      var i;

      for (i = 0; i < bytes.length; i++) {
        view[i] = bytes.charCodeAt(i) & 0xff;
      }
      return buf;
    });
  };

  FileReader.prototype.readAsDataURL = function (blob) {
    start(this, blob, function (bytes, b) {
      var type = (b && b.type) || 'application/octet-stream';

      if (typeof global.btoa === 'function') {
        try {
          return 'data:' + type + ';base64,' + global.btoa(bytes);
        } catch (e) { }
      }
      return 'data:' + type + ',' + encodeURIComponent(bytes);
    });
  };

  FileReader.prototype.abort = function () {
    if (this._timer !== null) {
      global.clearTimeout(this._timer);
      this._timer = null;
    }
    if (this.readyState !== LOADING) { return; }
    this.readyState = DONE;
    this.result = null;
    this.dispatchEvent(NSEventTarget.event('abort'));
    this.dispatchEvent(NSEventTarget.event('loadend'));
  };

  def('FileReader', FileReader);
})
