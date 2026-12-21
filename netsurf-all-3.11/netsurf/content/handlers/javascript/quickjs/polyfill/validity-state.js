/* ---- ValidityState --------------------------------------------------- *
 *
 * Constraint validation is fully implemented in nsk_forms.c and wired onto
 * every control, but the INTERFACE was suppressed, so the name did not
 * exist -- and `el.validity` handed back a plain Object that merely had
 * the right eleven properties on it. Both halves of that are load-bearing,
 * and vimeo.com's consent bundle (transcend-cdn's airgap.js) needs both:
 * it builds a URL validator out of a detached <input type=url> and the
 * interface's own accessor,
 *
 *     let e = document.createElementNS(NS, "input"); e.type = "url";
 *     let t = e.validity;
 *     let set = descriptor(HTMLInputElement, "value").set;
 *     let get = descriptor(ValidityState, "valid").get;   <-- ReferenceError
 *     return url => (set.call(e, url), get.call(t) ? ... : ...);
 *
 * which died on the global and took the rest of the module with it. Note
 * what it does after that: it reads `validity` ONCE and then calls the
 * getter again after every value change. A snapshot object answers the
 * question the element was asked when it was empty, for ever -- so
 * publishing the name alone would have turned a loud ReferenceError into
 * a URL validator that silently accepts everything.
 *
 * So `el.validity` becomes a real live ValidityState: one object per
 * element (the spec says the same object every time, and pages cache it),
 * whose eleven accessors live on the prototype and re-ask the native
 * getter on every read. The C side stays as it is -- its snapshot is now
 * the source each accessor reads, rather than the thing handed out.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, warn = nsk.warn;

  /* Order as in the IDL. `valid` is the one everything actually reads. */
  var FLAGS = ['valueMissing', 'typeMismatch', 'patternMismatch',
               'tooLong', 'tooShort', 'rangeUnderflow', 'rangeOverflow',
               'stepMismatch', 'badInput', 'customError', 'valid'];
  /* Every interface whose .bnd carries a validity getter. */
  var HOSTS = ['HTMLInputElement', 'HTMLTextAreaElement',
               'HTMLSelectElement', 'HTMLButtonElement',
               'HTMLFieldSetElement', 'HTMLOutputElement',
               'HTMLObjectElement'];
  var i, wrapped = 0;

  var ValidityState = function ValidityState() {
    throw new TypeError('Illegal constructor');
  };

  /* state -> { el, get }, and element -> state so that reading .validity
   * twice gives one object. The pair is circular, which is what keeping an
   * element alive through its ValidityState means; there is one of these
   * per form control that a script has asked about. */
  var sourceOf = new global.WeakMap();
  var stateOf = new global.WeakMap();

  function read(state, flag) {
    var src = sourceOf.get(state);
    var raw;

    if (src === undefined) {
      throw new TypeError('not a ValidityState');
    }
    raw = src.get.call(src.el);
    return !!(raw && raw[flag]);
  }

  function defineFlag(flag) {
    Object.defineProperty(ValidityState.prototype, flag, {
      get: function () { return read(this, flag); },
      /* IDL attributes are enumerable and configurable on the interface
       * prototype -- and enumerable is what makes a for-in over the
       * prototype (which is how a form library lists the failures) see
       * them at all. */
      enumerable: true,
      configurable: true
    });
  }

  for (i = 0; i < FLAGS.length; i++) {
    defineFlag(FLAGS[i]);
  }

  if (typeof global.Symbol === 'function' && global.Symbol.toStringTag) {
    try {
      Object.defineProperty(ValidityState.prototype,
                            global.Symbol.toStringTag,
                            { value: 'ValidityState',
                              configurable: true });
    } catch (e) { }
  }

  function wrapHost(name) {
    var C = global[name];
    var proto = (typeof C === 'function') ? C.prototype : null;
    var desc = proto &&
               Object.getOwnPropertyDescriptor(proto, 'validity');
    var native;

    /* Leave anything that is not the binding's own accessor alone. */
    if (!desc || typeof desc.get !== 'function') {
      return;
    }
    native = desc.get;

    Object.defineProperty(proto, 'validity', {
      get: function () {
        var state = stateOf.get(this);

        if (state === undefined) {
          state = Object.create(ValidityState.prototype);
          sourceOf.set(state, { el: this, get: native });
          stateOf.set(this, state);
        }
        return state;
      },
      enumerable: true,
      configurable: true
    });
    wrapped++;
  }

  for (i = 0; i < HOSTS.length; i++) {
    try {
      wrapHost(HOSTS[i]);
    } catch (e) {
      warn('ValidityState on ' + HOSTS[i] + ': ' + describe(e));
    }
  }

  /* Published even if nothing could be wrapped: the ReferenceError is
   * what kills a bundle, and an interface object with the right shape
   * still answers `descriptor(ValidityState, "valid")`. */
  def('ValidityState', ValidityState);

  if (wrapped === 0) {
    warn('ValidityState: no native validity getter to wrap');
  }
})
