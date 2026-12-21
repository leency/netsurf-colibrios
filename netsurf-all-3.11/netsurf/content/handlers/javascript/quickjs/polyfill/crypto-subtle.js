/* ---- the rest of crypto.subtle -------------------------------------- *
 *
 * HMAC, AES-GCM, AES-CBC, PBKDF2 and HKDF, over the primitives the
 * binding exposes (see WebIDL/webcrypto.idl). Everything above the
 * primitives is here: CryptoKey, the key store, JWK, and the promises
 * the API is defined in terms of.
 *
 * The key store is a closure, not a property of the key: a key object a
 * page holds carries no bytes anywhere page script can reach, which is
 * what makes `extractable: false` mean what it says. exportKey() refuses
 * such a key exactly as the spec requires.
 *
 * Absent, and detectable as absent: RSA, ECDSA and ECDH. A page that
 * feature-tests by calling generateKey() and catching gets the spec's
 * NotSupportedError and can fall back; one that assumes they work would
 * have got nonsense from a fake.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, warn = nsk.warn;

  var subtle = global.crypto && global.crypto.subtle;
  var proto;
  var prim = {};
  var names = ['__hmac', '__aesGcm', '__aesCbc', '__aesCtr',
               '__pbkdf2', '__hkdf'];
  var i;

  if (!subtle || typeof global.Promise !== 'function') {
    return;
  }
  proto = Object.getPrototypeOf(subtle) || subtle;

  for (i = 0; i < names.length; i++) {
    if (typeof proto[names[i]] !== 'function') {
      /* Said out loud: silence here is indistinguishable from a page
       * that never used crypto.subtle, and the one time it happened it
       * was a stale object file in the build, not a missing feature. */
      warn('crypto.subtle: the binding has no ' + names[i] +
           ', leaving digest() as the only method');
      return;
    }
    prim[names[i]] = proto[names[i]];
  }

  /* ---- key store ------------------------------------------------- */

  var storeKeys = [];
  var storeBytes = [];

  function keyMaterial(key) {
    var n = storeKeys.indexOf(key);

    return n < 0 ? null : storeBytes[n];
  }

  function CryptoKey(type, extractable, algorithm, usages) {
    this.type = type;
    this.extractable = !!extractable;
    this.algorithm = algorithm;
    this.usages = usages;
  }

  function makeKey(bytes, algorithm, extractable, usages) {
    var key = new CryptoKey('secret', extractable, algorithm,
                            (usages || []).slice(0));

    storeKeys.push(key);
    storeBytes.push(bytes);
    return key;
  }

  /* ---- bytes ----------------------------------------------------- */

  function cryptoError(name, message) {
    var e = new Error(message || name);

    e.name = name;
    return e;
  }

  /* Anything BufferSource, as a Uint8Array over the same bytes. */
  function toBytes(v, what) {
    if (v === undefined || v === null) {
      return new Uint8Array(0);
    }
    if (v instanceof Uint8Array) {
      return v;
    }
    if (typeof ArrayBuffer === 'function' && v instanceof ArrayBuffer) {
      return new Uint8Array(v);
    }
    if (v.buffer && typeof v.byteLength === 'number') {
      return new Uint8Array(v.buffer, v.byteOffset || 0, v.byteLength);
    }
    throw new TypeError((what || 'argument') +
                        ' must be a BufferSource');
  }

  /* The API is defined to hand back ArrayBuffers, not views. */
  function toBuffer(u8) {
    if (u8.byteOffset === 0 && u8.byteLength === u8.buffer.byteLength) {
      return u8.buffer;
    }
    return u8.slice().buffer;
  }

  function b64urlEncode(u8) {
    var s = '';
    var i;

    for (i = 0; i < u8.length; i++) {
      s += String.fromCharCode(u8[i]);
    }
    return global.btoa(s).replace(/\+/g, '-').replace(/\//g, '_')
                         .replace(/=+$/, '');
  }

  function b64urlDecode(str) {
    var s = String(str).replace(/-/g, '+').replace(/_/g, '/');
    var bin, out, i;

    while (s.length % 4 !== 0) {
      s += '=';
    }
    bin = global.atob(s);
    out = new Uint8Array(bin.length);
    for (i = 0; i < bin.length; i++) {
      out[i] = bin.charCodeAt(i);
    }
    return out;
  }

  /* ---- algorithm normalisation ----------------------------------- */

  var ALGS = ['HMAC', 'AES-GCM', 'AES-CBC', 'AES-CTR', 'PBKDF2',
              'HKDF'];
  var HASHES = ['SHA-1', 'SHA-256', 'SHA-384', 'SHA-512'];

  function upperName(v) {
    var s = String(v).toUpperCase();

    /* The spec matches algorithm names case-insensitively; the names
     * themselves are spelled with the hyphen. */
    return s;
  }

  function normAlg(alg, what) {
    var out;

    if (alg === undefined || alg === null) {
      throw new TypeError((what || 'algorithm') + ' is required');
    }
    if (typeof alg === 'string') {
      out = { name: upperName(alg) };
    } else {
      out = {};
      Object.keys(alg).forEach(function (k) { out[k] = alg[k]; });
      out.name = upperName(alg.name);
    }
    if (ALGS.indexOf(out.name) < 0) {
      throw cryptoError('NotSupportedError',
          'crypto.subtle has no ' + out.name +
          ' (HMAC, AES-GCM, AES-CBC, AES-CTR, PBKDF2 and HKDF are'
          + ' implemented)');
    }
    return out;
  }

  function normHash(hash) {
    var name;

    if (hash === undefined || hash === null) {
      throw new TypeError('a hash is required');
    }
    name = upperName(typeof hash === 'string' ? hash : hash.name);
    if (HASHES.indexOf(name) < 0) {
      throw cryptoError('NotSupportedError', 'unsupported hash ' + name);
    }
    return name;
  }

  function requireUsage(key, usage) {
    if (key.usages && key.usages.indexOf(usage) < 0) {
      throw cryptoError('InvalidAccessError',
                        'this key is not allowed to ' + usage);
    }
  }

  function keyFor(key, algName, usage) {
    var bytes = keyMaterial(key);

    if (!bytes) {
      throw cryptoError('InvalidAccessError',
                        'not a CryptoKey from this implementation');
    }
    if (key.algorithm && upperName(key.algorithm.name) !== algName) {
      throw cryptoError('InvalidAccessError',
                        'this key is for ' + key.algorithm.name);
    }
    requireUsage(key, usage);
    return bytes;
  }

  /* Run a synchronous operation as the promise the API returns. */
  function promised(fn) {
    return function () {
      var args = arguments;
      var self = this;

      return new global.Promise(function (resolve, reject) {
        try {
          resolve(fn.apply(self, args));
        } catch (e) {
          reject(e);
        }
      });
    };
  }

  function randomBytes(n) {
    var out = new Uint8Array(n);

    if (global.crypto && typeof global.crypto.getRandomValues ===
        'function') {
      global.crypto.getRandomValues(out);
      return out;
    }
    throw cryptoError('OperationError', 'no randomness available');
  }

  /* ---- importKey / exportKey / generateKey ----------------------- */

  function importRaw(bytes, alg, extractable, usages) {
    var algorithm;

    if (alg.name === 'HMAC') {
      algorithm = { name: 'HMAC', hash: { name: normHash(alg.hash) },
                    length: bytes.length * 8 };
    } else if (alg.name === 'AES-GCM' || alg.name === 'AES-CBC' ||
               alg.name === 'AES-CTR') {
      if (bytes.length !== 16 && bytes.length !== 24 &&
          bytes.length !== 32) {
        throw cryptoError('DataError',
                          'an AES key is 128, 192 or 256 bits');
      }
      algorithm = { name: alg.name, length: bytes.length * 8 };
    } else {
      /* PBKDF2 and HKDF keys are just the input keying material, and
       * the spec says they must not be extractable. */
      algorithm = { name: alg.name };
      extractable = false;
    }

    return makeKey(bytes, algorithm, extractable, usages);
  }

  proto.importKey = promised(function (format, keyData, algorithm,
                                       extractable, keyUsages) {
    var alg = normAlg(algorithm);
    var bytes;

    format = String(format);
    if (format === 'raw') {
      bytes = toBytes(keyData, 'keyData');
    } else if (format === 'jwk') {
      if (!keyData || keyData.kty !== 'oct' ||
          typeof keyData.k !== 'string') {
        throw cryptoError('DataError',
            'only symmetric ("oct") JSON Web Keys are supported');
      }
      bytes = b64urlDecode(keyData.k);
    } else {
      throw cryptoError('NotSupportedError',
          'only the "raw" and "jwk" key formats are supported');
    }

    return importRaw(bytes, alg, extractable, keyUsages);
  });

  proto.exportKey = promised(function (format, key) {
    var bytes = keyMaterial(key);
    var jwk;

    if (!bytes) {
      throw cryptoError('InvalidAccessError',
                        'not a CryptoKey from this implementation');
    }
    if (!key.extractable) {
      throw cryptoError('InvalidAccessError',
                        'this key is not extractable');
    }

    format = String(format);
    if (format === 'raw') {
      return toBuffer(bytes);
    }
    if (format !== 'jwk') {
      throw cryptoError('NotSupportedError',
          'only the "raw" and "jwk" key formats are supported');
    }

    jwk = { kty: 'oct', k: b64urlEncode(bytes), ext: true,
            key_ops: (key.usages || []).slice(0) };
    if (key.algorithm.name === 'HMAC') {
      jwk.alg = 'HS' + key.algorithm.hash.name.replace('SHA-', '');
    } else if (key.algorithm.name === 'AES-GCM') {
      jwk.alg = 'A' + key.algorithm.length + 'GCM';
    } else if (key.algorithm.name === 'AES-CBC') {
      jwk.alg = 'A' + key.algorithm.length + 'CBC';
    } else if (key.algorithm.name === 'AES-CTR') {
      jwk.alg = 'A' + key.algorithm.length + 'CTR';
    }
    return jwk;
  });

  proto.generateKey = promised(function (algorithm, extractable, usages) {
    var alg = normAlg(algorithm);
    var bits;

    if (alg.name === 'HMAC') {
      var hash = normHash(alg.hash);

      /* The spec's default is the hash's block size. */
      bits = alg.length ? Number(alg.length) :
             (hash === 'SHA-384' || hash === 'SHA-512' ? 1024 : 512);
      if (bits <= 0 || (bits % 8) !== 0) {
        throw cryptoError('OperationError', 'invalid HMAC key length');
      }
      return makeKey(randomBytes(bits / 8),
                     { name: 'HMAC', hash: { name: hash }, length: bits },
                     extractable, usages);
    }
    if (alg.name === 'AES-GCM' || alg.name === 'AES-CBC' ||
        alg.name === 'AES-CTR') {
      bits = Number(alg.length);
      if (bits !== 128 && bits !== 192 && bits !== 256) {
        throw cryptoError('OperationError',
                          'an AES key is 128, 192 or 256 bits');
      }
      return makeKey(randomBytes(bits / 8),
                     { name: alg.name, length: bits },
                     extractable, usages);
    }
    throw cryptoError('NotSupportedError',
        alg.name + ' keys are derived, not generated');
  });

  /* ---- sign / verify --------------------------------------------- */

  proto.sign = promised(function (algorithm, key, data) {
    var alg = normAlg(algorithm);
    var bytes = keyFor(key, 'HMAC', 'sign');

    if (alg.name !== 'HMAC') {
      throw cryptoError('NotSupportedError',
                        'only HMAC signatures are implemented');
    }
    return toBuffer(prim.__hmac.call(subtle, key.algorithm.hash.name,
                                     bytes, toBytes(data, 'data')));
  });

  proto.verify = promised(function (algorithm, key, signature, data) {
    var alg = normAlg(algorithm);
    var bytes = keyFor(key, 'HMAC', 'verify');
    var got, want, diff, i;

    if (alg.name !== 'HMAC') {
      throw cryptoError('NotSupportedError',
                        'only HMAC signatures are implemented');
    }
    got = prim.__hmac.call(subtle, key.algorithm.hash.name, bytes,
                           toBytes(data, 'data'));
    want = toBytes(signature, 'signature');

    /* Compared without an early exit: how long a comparison takes must
     * not depend on where the first wrong byte is. */
    diff = got.length ^ want.length;
    for (i = 0; i < got.length && i < want.length; i++) {
      diff |= got[i] ^ want[i];
    }
    return diff === 0;
  });

  /* ---- encrypt / decrypt ----------------------------------------- */

  function aes(encrypting, algorithm, key, data) {
    var alg = normAlg(algorithm);
    var bytes = keyFor(key, alg.name, encrypting ? 'encrypt' : 'decrypt');
    var iv = toBytes(alg.iv, 'iv');

    if (alg.name === 'AES-GCM') {
      return toBuffer(prim.__aesGcm.call(subtle, encrypting, bytes, iv,
                        toBytes(data, 'data'),
                        alg.additionalData === undefined ? null :
                            toBytes(alg.additionalData, 'additionalData'),
                        alg.tagLength === undefined ? 128 :
                            Number(alg.tagLength)));
    }
    if (alg.name === 'AES-CBC') {
      return toBuffer(prim.__aesCbc.call(subtle, encrypting, bytes, iv,
                                         toBytes(data, 'data')));
    }
    if (alg.name === 'AES-CTR') {
      /* CTR is symmetric: the same keystream both ways, so there is
       * no direction to pass. The counter block is `counter`, not
       * `iv`, and `length` says how many of its low bits count. */
      return toBuffer(prim.__aesCtr.call(subtle, bytes,
                        toBytes(alg.counter, 'counter'),
                        alg.length === undefined ? 64 :
                            Number(alg.length),
                        toBytes(data, 'data')));
    }
    throw cryptoError('NotSupportedError',
        alg.name + ' cannot encrypt (AES-GCM, AES-CBC and AES-CTR'
        + ' can)');
  }

  proto.encrypt = promised(function (algorithm, key, data) {
    return aes(true, algorithm, key, data);
  });

  proto.decrypt = promised(function (algorithm, key, data) {
    return aes(false, algorithm, key, data);
  });

  /* ---- deriveBits / deriveKey ------------------------------------ */

  function derive(algorithm, baseKey, length, usage) {
    var alg = normAlg(algorithm);
    var bytes = keyFor(baseKey, alg.name, usage || 'deriveBits');
    var bits = Number(length);

    if (!(bits > 0) || (bits % 8) !== 0) {
      throw cryptoError('OperationError',
                        'a derived length must be a positive multiple of 8');
    }

    if (alg.name === 'PBKDF2') {
      return prim.__pbkdf2.call(subtle, normHash(alg.hash), bytes,
                                toBytes(alg.salt, 'salt'),
                                Number(alg.iterations) || 0, bits);
    }
    if (alg.name === 'HKDF') {
      return prim.__hkdf.call(subtle, normHash(alg.hash), bytes,
                              toBytes(alg.salt, 'salt'),
                              toBytes(alg.info, 'info'), bits);
    }
    throw cryptoError('NotSupportedError',
        alg.name + ' cannot derive bits (PBKDF2 and HKDF can)');
  }

  proto.deriveBits = promised(function (algorithm, baseKey, length) {
    return toBuffer(derive(algorithm, baseKey, length));
  });

  proto.deriveKey = promised(function (algorithm, baseKey, derivedAlg,
                                       extractable, usages) {
    var target = normAlg(derivedAlg);
    var bits;

    if (target.name === 'HMAC') {
      var hash = normHash(target.hash);

      bits = target.length ? Number(target.length) :
             (hash === 'SHA-384' || hash === 'SHA-512' ? 1024 : 512);
    } else if (target.name === 'AES-GCM' || target.name === 'AES-CBC' ||
               target.name === 'AES-CTR') {
      bits = Number(target.length);
      if (bits !== 128 && bits !== 192 && bits !== 256) {
        throw cryptoError('OperationError',
                          'an AES key is 128, 192 or 256 bits');
      }
    } else {
      throw cryptoError('NotSupportedError',
          'cannot derive a ' + target.name + ' key');
    }

    /* The usage this path requires is 'deriveKey', not 'deriveBits'. */
    return importRaw(derive(algorithm, baseKey, bits, 'deriveKey'),
                     target, extractable, usages);
  });

  if (typeof global.CryptoKey !== 'function') {
    def('CryptoKey', CryptoKey);
  }
})
