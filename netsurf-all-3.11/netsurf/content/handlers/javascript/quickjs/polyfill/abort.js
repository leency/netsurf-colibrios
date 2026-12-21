/* ---- AbortController / AbortSignal --------------------------------- *
 * Needed before fetch, and needed even by code that never aborts
 * anything: a bundle that writes `new AbortController()` on the way into
 * a request gets a ReferenceError, not a degraded fetch. Gitea's Actions
 * run view is that case -- startPollingCurrentRun() constructs one at
 * mount time, so the throw unwound the Vue mount and the whole job/step
 * list stayed empty on git.kolibrios.org.
 *
 * XHR has a real abort(), so this is a genuine cancel rather than a
 * shape-only stub: the fetch below wires signal -> xhr.abort().
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, nsSetTimeout = nsk.nsSetTimeout;

  function abortError(reason) {
    if (reason !== undefined) {
      return reason;
    }
    /* Real browsers reject with a DOMException named AbortError, and code
     * does test `err.name === 'AbortError'` to tell a cancel apart from a
     * failure. Use the native one when the build has it. */
    if (typeof global.DOMException === 'function') {
      try {
        return new global.DOMException('The operation was aborted.',
                                       'AbortError');
      } catch (e) { }
    }
    var err = new Error('The operation was aborted.');
    err.name = 'AbortError';
    return err;
  }

  function AbortSignal() {
    this.aborted = false;
    this.reason = undefined;
    this.onabort = null;
    this._listeners = [];
  }
  AbortSignal.prototype.addEventListener = function (type, cb) {
    if (type === 'abort' && cb) {
      this._listeners.push(cb);
    }
  };
  AbortSignal.prototype.removeEventListener = function (type, cb) {
    if (type !== 'abort') {
      return;
    }
    for (var i = 0; i < this._listeners.length; i++) {
      if (this._listeners[i] === cb) {
        this._listeners.splice(i, 1);
        return;
      }
    }
  };
  AbortSignal.prototype.throwIfAborted = function () {
    if (this.aborted) {
      throw this.reason;
    }
  };
  AbortSignal.prototype.dispatchEvent = function (evt) {
    this._fire(evt);
    return true;
  };
  AbortSignal.prototype._fire = function (evt) {
    var listeners = this._listeners.slice();

    /* One throwing listener must not stop the rest, nor unwind into
     * whoever called abort(). */
    if (typeof this.onabort === 'function') {
      try {
        this.onabort.call(this, evt);
      } catch (e) { }
    }
    for (var i = 0; i < listeners.length; i++) {
      try {
        if (typeof listeners[i] === 'function') {
          listeners[i].call(this, evt);
        } else if (typeof listeners[i].handleEvent === 'function') {
          listeners[i].handleEvent(evt);
        }
      } catch (e) { }
    }
    /* An abort fires once; drop the list so a retained signal does not
     * keep its subscribers alive. */
    this._listeners = [];
  };
  AbortSignal.prototype._abort = function (reason) {
    if (this.aborted) {
      return;
    }
    this.aborted = true;
    this.reason = abortError(reason);
    this._fire({ type: 'abort', target: this, currentTarget: this });
  };
  AbortSignal.abort = function (reason) {
    var signal = new AbortSignal();

    signal.aborted = true;
    signal.reason = abortError(reason);
    return signal;
  };
  AbortSignal.timeout = function (ms) {
    var signal = new AbortSignal();

    if (typeof nsSetTimeout === 'function') {
      nsSetTimeout(function () {
        var err = new Error('The operation timed out.');

        err.name = 'TimeoutError';
        signal._abort(err);
      }, ms);
    }
    return signal;
  };

  /* AbortSignal.any(): one signal that follows several.
   *
   * The idiom behind every "this request, or the page going away, or a two
   * second timeout" -- and chatgpt.com's composer builds its runtime probes
   * out of exactly that. Missing, the call throws inside an async function,
   * the probe's promise never settles, and the composer sits in its
   * "loading" state forever with the Send button disabled: the question
   * cannot be sent by Enter or by the button, and nothing reports an error.
   *
   * If any source is already aborted the result is born aborted, carrying
   * that reason; otherwise the first to abort wins and the rest are
   * unsubscribed.
   */
  AbortSignal.any = function (signals) {
    var list = [], out = new AbortSignal();
    var i, s, followers = [];

    if (signals != null) {
      for (i = 0; i < signals.length; i++) {
        list.push(signals[i]);
      }
    }

    for (i = 0; i < list.length; i++) {
      s = list[i];
      if (s && s.aborted) {
        out.aborted = true;
        out.reason = s.reason;
        return out;
      }
    }

    function stop() {
      for (var j = 0; j < followers.length; j++) {
        try {
          followers[j].sig.removeEventListener('abort', followers[j].fn);
        } catch (e) { }
      }
      followers = [];
    }

    for (i = 0; i < list.length; i++) {
      s = list[i];
      if (!s || typeof s.addEventListener !== 'function') {
        continue;
      }
      (function (sig) {
        var fn = function () {
          stop();
          out._abort(sig.reason);
        };
        followers.push({ sig: sig, fn: fn });
        sig.addEventListener('abort', fn);
      })(s);
    }

    return out;
  };

  function AbortController() {
    this.signal = new AbortSignal();
  }
  AbortController.prototype.abort = function (reason) {
    this.signal._abort(reason);
  };

  if (typeof global.AbortSignal !== 'function') {
    def('AbortSignal', AbortSignal);
  }
  if (typeof global.AbortController !== 'function') {
    def('AbortController', AbortController);
  }

  return { abortError: abortError };
})
