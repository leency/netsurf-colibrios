/* ---- SecurityPolicyViolationEvent --------------------------------- *
 * No binding declares it, so the name did not exist at all -- and it is
 * one of the three interfaces transcend-cdn's airgap.js constructs at
 * load, to find out whether `isTrusted` is an own property or an
 * inherited accessor:
 *
 *     (getOwnPropertyDescriptor(new C(type), "isTrusted") || fallback).get
 *
 * with C in turn Event, UIEvent and SecurityPolicyViolationEvent.
 * `new undefined(...)` is a TypeError, and the consent bundle died on the
 * third one.
 *
 * This does not pretend we enforce CSP: nothing ever dispatches one of
 * these. What it provides is the interface -- a real Event subclass that
 * constructs, carries the report members from its init dictionary with
 * the spec's defaults, and answers instanceof.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  /* The report members, with the defaults the spec gives them. */
  var FIELDS = {
    documentURI: '', referrer: '', blockedURI: '', violatedDirective: '',
    effectiveDirective: '', originalPolicy: '', sourceFile: '',
    sample: '', disposition: 'report', statusCode: 0,
    lineNumber: 0, columnNumber: 0
  };

  if (typeof global.SecurityPolicyViolationEvent === 'function' ||
      typeof global.Event !== 'function' || !global.Event.prototype) {
    return;
  }

  /* Event is still the Window-init stub at this point -- generics.js runs
   * after this file and replaces it -- but the stub already carries the
   * BOUND prototype, which is the object that has to be inherited and the
   * one the real constructor keeps. */
  var proto = Object.create(global.Event.prototype);

  var SPVEvent = function SecurityPolicyViolationEvent(type, init) {
    var i = init || {};
    var doc = global.document;
    var ev, key;

    if (type === undefined) {
      throw new TypeError('an event type is required');
    }
    if (!doc || typeof doc.createEvent !== 'function') {
      throw new TypeError('no document to build an event from');
    }
    ev = doc.createEvent('Event');
    ev.initEvent(String(type), !!i.bubbles, !!i.cancelable,
                 !!i.composed);
    Object.setPrototypeOf(ev, proto);

    for (key in FIELDS) {
      if (!Object.prototype.hasOwnProperty.call(FIELDS, key)) {
        continue;
      }
      try {
        Object.defineProperty(ev, key, {
          value: i[key] === undefined ? FIELDS[key] : i[key],
          writable: true, enumerable: true, configurable: true
        });
      } catch (e) { }
    }
    return ev;
  };

  SPVEvent.prototype = proto;
  try {
    Object.defineProperty(proto, 'constructor',
                          { value: SPVEvent, writable: true,
                            configurable: true });
  } catch (e) { }

  def('SecurityPolicyViolationEvent', SPVEvent);
})
