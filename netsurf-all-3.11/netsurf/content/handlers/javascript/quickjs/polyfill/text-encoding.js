/* ---- TextEncoder / TextDecoder ------------------------------------ *
 * Absent entirely -- not even a stub interface -- so a bundle touching
 * one dies with a ReferenceError (imgur's main.js does).  Typed arrays
 * come from the engine, so only the UTF-8 codec is missing. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  function utf8Encode(str) {
    var out = [];

    str = String(str);
    for (var i = 0; i < str.length; i++) {
      var c = str.charCodeAt(i);

      if (c >= 0xD800 && c <= 0xDBFF && i + 1 < str.length) {
        var low = str.charCodeAt(i + 1);
        if (low >= 0xDC00 && low <= 0xDFFF) {
          c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
          i++;
        }
      }
      if (c >= 0xD800 && c <= 0xDFFF) {
        c = 0xFFFD;			/* unpaired surrogate */
      }

      if (c < 0x80) {
        out.push(c);
      } else if (c < 0x800) {
        out.push(0xC0 | (c >> 6), 0x80 | (c & 0x3F));
      } else if (c < 0x10000) {
        out.push(0xE0 | (c >> 12), 0x80 | ((c >> 6) & 0x3F),
                 0x80 | (c & 0x3F));
      } else {
        out.push(0xF0 | (c >> 18), 0x80 | ((c >> 12) & 0x3F),
                 0x80 | ((c >> 6) & 0x3F), 0x80 | (c & 0x3F));
      }
    }
    return out;
  }

  function toByteArray(input) {
    if (input === undefined || input === null) {
      return [];
    }
    /* instanceof alone is not enough: a buffer made in another realm (a
     * worker, an iframe) is an ArrayBuffer that fails it, and would then
     * fall through to the array-like return and decode as nothing. */
    if ((typeof ArrayBuffer === 'function' && input instanceof ArrayBuffer) ||
        Object.prototype.toString.call(input) === '[object ArrayBuffer]') {
      return new Uint8Array(input);
    }
    /* Any view: honour byteOffset/byteLength rather than the whole buffer. */
    if (input.buffer && typeof input.byteOffset === 'number' &&
        typeof input.byteLength === 'number') {
      return new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
    }
    return input;			/* already array-like */
  }

  function utf8Decode(bytes, fatal) {
    var out = [];
    var i = 0;
    var len = bytes.length;

    function bad() {
      if (fatal) {
        throw new TypeError('The encoded data was not valid UTF-8');
      }
      out.push(0xFFFD);
    }

    while (i < len) {
      var b = bytes[i++] & 0xFF;
      var needed, cp;
      /* Narrowing the accepted range of the *first* continuation byte is
       * what rejects overlongs, surrogates and >U+10FFFF, and it rejects
       * them one byte in -- so a bad sequence yields one U+FFFD per byte,
       * as the encoding standard requires, not one for the whole run. */
      var lower = 0x80, upper = 0xBF;

      if (b < 0x80) {
        out.push(b);
        continue;
      } else if (b >= 0xC2 && b <= 0xDF) {
        needed = 1; cp = b & 0x1F;
      } else if (b >= 0xE0 && b <= 0xEF) {
        needed = 2; cp = b & 0x0F;
        if (b === 0xE0) { lower = 0xA0; }	/* no overlong 3-byte */
        if (b === 0xED) { upper = 0x9F; }	/* no surrogate */
      } else if (b >= 0xF0 && b <= 0xF4) {
        needed = 3; cp = b & 0x07;
        if (b === 0xF0) { lower = 0x90; }	/* no overlong 4-byte */
        if (b === 0xF4) { upper = 0x8F; }	/* no >U+10FFFF */
      } else {
        bad();				/* continuation, or C0/C1/F5+ */
        continue;
      }

      var seen = 0;
      while (seen < needed && i < len) {
        var cb = bytes[i] & 0xFF;
        if (cb < lower || cb > upper) {
          break;			/* leave i: the byte starts afresh */
        }
        lower = 0x80; upper = 0xBF;
        cp = (cp << 6) | (cb & 0x3F);
        i++; seen++;
      }
      if (seen !== needed) {
        bad();
        continue;
      }

      if (cp < 0x10000) {
        out.push(cp);
      } else {
        cp -= 0x10000;
        out.push(0xD800 + (cp >> 10), 0xDC00 + (cp & 0x3FF));
      }
    }

    /* Chunked so a large buffer cannot blow the argument limit. */
    var str = '';
    for (var k = 0; k < out.length; k += 4096) {
      str += String.fromCharCode.apply(String,
                                       out.slice(k, k + 4096));
    }
    return str;
  }

  /* The two loops above are the fallback, not the path. The engine converts
   * between JS strings and UTF-8 in C for every string it hands out or takes
   * in, so __nsUtf8Encode/__nsUtf8Decode do the whole conversion there; the
   * JS above runs only on a host without the bindings (the node harness) and
   * for input the C side declines. Both were measurably hot without this:
   * utf8Encode was 4% of Sheets' samples (2026-09-01) and utf8Decode was the
   * hottest shim function of the whole 2026-09-04 sweep, 600 samples over 11
   * sites. */
  var nativeUtf8Encode = (typeof global.__nsUtf8Encode === 'function') ?
      global.__nsUtf8Encode : null;
  var nativeUtf8Decode = (typeof global.__nsUtf8Decode === 'function') ?
      global.__nsUtf8Decode : null;

  /* str -> Uint8Array, for every caller that wants bytes rather than the
   * array the JS loop builds. */
  function encodeUtf8(str) {
    str = (str === undefined) ? '' : String(str);
    if (nativeUtf8Encode) {
      return nativeUtf8Encode(str);
    }
    return new Uint8Array(utf8Encode(str));
  }

  /* BufferSource | byte array -> str. The binding answers null for anything
   * it will not do -- a plain array, an allocation failure, ill-formed input
   * under `fatal` -- and the JS decoder then runs, which is where the fatal
   * TypeError comes from. */
  function decodeUtf8(input, fatal) {
    var bytes = input, text;

    if (nativeUtf8Decode) {
      /* TextDecoderStream carries bytes over in a plain array, which has no
       * backing buffer for the binding to read. One wrap is still far
       * cheaper than the byte-at-a-time walk. */
      if (bytes !== null && bytes !== undefined &&
          bytes.buffer === undefined && typeof bytes.length === 'number') {
        bytes = new Uint8Array(bytes);
      }
      text = nativeUtf8Decode(bytes, !!fatal);
      if (typeof text === 'string') {
        return text;
      }
    }
    return utf8Decode(toByteArray(input), fatal);
  }

  /* BufferSource | byte array -> Uint8Array over the same bytes, no copy
   * for a buffer or a view. */
  function toU8(input) {
    if (input === undefined || input === null) {
      return new Uint8Array(0);
    }
    if (input instanceof ArrayBuffer) {
      return new Uint8Array(input);
    }
    if (ArrayBuffer.isView(input)) {
      return new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
    }
    return new Uint8Array(input);
  }

  /* UTF-16 bytes -> str.
   *
   * Monaco builds the HTML of every rendered line in a Uint16Array and reads
   * it back through TextDecoder('UTF-16LE') (vs/base/common/stringBuilder).
   * With only UTF-8 here, each code unit came out as its low byte plus a
   * NUL, and the editor's view drew `<\0d\0i\0v\0 ...` as text instead of
   * elements -- every line of VS Code was garbage and everything that read
   * the line DOM afterwards threw (tests/vscode, 2026-09-05).
   *
   * An aligned little-endian view is read in place; anything else is
   * re-packed. String.fromCharCode over 8K-unit chunks, as utf8Decode does. */
  function decodeUtf16(input, bigEndian, fatal) {
    var bytes = toU8(input);
    var n = bytes.length & ~1;
    var units, i, out = [], CHUNK = 8192;

    if (!bigEndian && (bytes.byteOffset & 1) === 0) {
      units = new Uint16Array(bytes.buffer, bytes.byteOffset, n >> 1);
    } else {
      units = new Uint16Array(n >> 1);
      if (bigEndian) {
        for (i = 0; i < n; i += 2) {
          units[i >> 1] = (bytes[i] << 8) | bytes[i + 1];
        }
      } else {
        for (i = 0; i < n; i += 2) {
          units[i >> 1] = bytes[i] | (bytes[i + 1] << 8);
        }
      }
    }
    for (i = 0; i < units.length; i += CHUNK) {
      out.push(String.fromCharCode.apply(null, units.subarray(i, i + CHUNK)));
    }
    if (n !== bytes.length) {
      if (fatal) {
        throw new TypeError('The encoded data was not valid.');
      }
      out.push('�');
    }
    return out.join('');
  }

  function TextEncoderImpl() { }

  Object.defineProperty(TextEncoderImpl.prototype, 'encoding', {
    configurable: true, enumerable: true,
    get: function () { return 'utf-8'; }
  });

  TextEncoderImpl.prototype.encode = function (str) {
    return encodeUtf8(str);
  };

  TextEncoderImpl.prototype.encodeInto = function (str, dest) {
    var bytes = encodeUtf8(str);
    var n = Math.min(bytes.length, dest.length);
    var i;

    if (typeof dest.set === 'function' && typeof bytes.subarray === 'function') {
      dest.set(bytes.subarray(0, n));
    } else {
      for (i = 0; i < n; i++) {
        dest[i] = bytes[i];
      }
    }
    /* read is only exact when everything fitted; close enough otherwise. */
    return { read: n === bytes.length ? String(str).length : n, written: n };
  };

  function TextDecoderImpl(label, options) {
    var name = String(label === undefined ? 'utf-8' : label).toLowerCase();

    /* UTF-8 and UTF-16 are implemented; the ASCII-ish labels are subsets
     * of UTF-8 in practice, and anything else is decoded as UTF-8 rather
     * than refused. Labels per the Encoding standard's table. */
    if (name === 'utf8' || name === 'unicode-1-1-utf-8') {
      name = 'utf-8';
    } else if (name === 'utf-16' || name === 'utf-16le' || name === 'ucs-2' ||
               name === 'unicode' || name === 'csunicode' ||
               name === 'iso-10646-ucs-2' || name === 'unicodefeff') {
      name = 'utf-16le';
    } else if (name === 'utf-16be' || name === 'unicodefffe') {
      name = 'utf-16be';
    }
    this._encoding = name;
    this._fatal = !!(options && options.fatal);
    this._bom = !(options && options.ignoreBOM);
  }

  Object.defineProperty(TextDecoderImpl.prototype, 'encoding', {
    configurable: true, enumerable: true,
    get: function () { return this._encoding; }
  });
  Object.defineProperty(TextDecoderImpl.prototype, 'fatal', {
    configurable: true, enumerable: true,
    get: function () { return this._fatal; }
  });

  TextDecoderImpl.prototype.decode = function (input) {
    var text;

    if (this._encoding === 'utf-16le' || this._encoding === 'utf-16be') {
      text = decodeUtf16(input, this._encoding === 'utf-16be', this._fatal);
    } else {
      text = decodeUtf8(input, this._fatal);
    }

    if (this._bom && text.charAt(0) === '﻿') {
      text = text.substring(1);
    }
    return text;
  };

  def('TextEncoder', TextEncoderImpl);
  def('TextDecoder', TextDecoderImpl);

  return { decodeUtf8: decodeUtf8, encodeUtf8: encodeUtf8,
           toByteArray: toByteArray };
})
