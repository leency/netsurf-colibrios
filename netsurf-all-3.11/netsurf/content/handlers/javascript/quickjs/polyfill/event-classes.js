/* ---- the constructible event classes -----------------------------------
 *
 * MessageEvent, StorageEvent, ErrorEvent and CloseEvent are never created
 * by the engine here -- the pages that meet them get them from polyfilled
 * machinery (MessagePort, WebSocket wrappers, storage mirrors) or build
 * them themselves.  The generated C interfaces made `new MessageEvent(...)`
 * throw and every property on the prototype read undefined, so a page
 * constructing one to re-dispatch -- the standard way to fan a message out
 * -- died on the constructor.  Plain JS classes replace them: the field
 * set is exactly the init dictionary, which is all any consumer reads.
 */
/* Built on a REAL event, the way SecurityPolicyViolationEvent below is:
 * document.createEvent('Event') + initEvent(), then the prototype is
 * swapped for this class's and the init dictionary's fields are defined on
 * top.
 *
 * A plain JS object was not enough, and the reason is dispatchEvent:
 * nsq_dispatch_event() (qjs_events.c) takes only an object of the native
 * Event class and throws a TypeError for anything else -- so
 * `el.dispatchEvent(new ProgressEvent('progress'))` would fail, and
 * re-dispatching is precisely what these classes exist for (github's fetch
 * shim builds a ProgressEvent to fan a download event out). The check is
 * on the object itself, so an intermediate prototype of our own does not
 * get in its way.
 *
 * The fallback is the old plain object: a worker has no document, and a
 * synthetic event that cannot be dispatched is still better than a
 * constructor that throws. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  function evClass(type_dflt, fields) {
    var proto = null;

    function classProto() {
      if (proto === null) {
        proto = (global.Event && global.Event.prototype) ?
          Object.create(global.Event.prototype) : {};
        proto.preventDefault = proto.preventDefault || function () {
          if (this.cancelable) this.defaultPrevented = true;
        };
        proto.stopPropagation = proto.stopPropagation || function () { };
        proto.stopImmediatePropagation =
          proto.stopImmediatePropagation || function () { };
        try {
          Object.defineProperty(proto, 'constructor',
                                { value: C, writable: true,
                                  configurable: true });
        } catch (e) { }
      }
      return proto;
    }

    function define(ev, key, value) {
      try {
        Object.defineProperty(ev, key, {
          value: value, writable: true, enumerable: true, configurable: true
        });
      } catch (e) {
        try { ev[key] = value; } catch (e2) { }
      }
    }

    var C = function (type, init) {
      var t = type === undefined ? type_dflt : String(type);
      var doc = global.document;
      var ev = null, i, name;

      if (doc && typeof doc.createEvent === 'function') {
        try {
          ev = doc.createEvent('Event');
          ev.initEvent(t, !!(init && init.bubbles),
                       !!(init && init.cancelable),
                       !!(init && init.composed));
          Object.setPrototypeOf(ev, classProto());
        } catch (e) { ev = null; }
      }
      if (ev === null) {
        ev = this;
        Object.setPrototypeOf(ev, classProto());
        define(ev, 'type', t);
        define(ev, 'bubbles', !!(init && init.bubbles));
        define(ev, 'cancelable', !!(init && init.cancelable));
        define(ev, 'defaultPrevented', false);
        define(ev, 'isTrusted', false);
        define(ev, 'target', null);
        define(ev, 'currentTarget', null);
        define(ev, 'timeStamp', Date.now());
      }
      for (i = 0; i < fields.length; i++) {
        name = fields[i];
        define(ev, name, init && init[name] !== undefined ?
               init[name] : evDefaults[name]);
      }
      return ev;
    };

    /* The prototype has to exist before the first `new`, but building it
     * touches global.Event -- which generics.js replaces after this file
     * runs. An accessor defers the read to construction time. */
    try {
      Object.defineProperty(C, 'prototype', {
        get: classProto, configurable: true
      });
    } catch (e) {
      C.prototype = classProto();
    }
    return C;
  }
  var evDefaults = {
    data: null, origin: '', lastEventId: '', source: null, ports: [],
    key: null, oldValue: null, newValue: null, url: '', storageArea: null,
    message: '', filename: '', lineno: 0, colno: 0, error: null,
    wasClean: false, code: 0, reason: '',
    lengthComputable: false, loaded: 0, total: 0
  };
  def('MessageEvent', evClass('message',
      ['data', 'origin', 'lastEventId', 'source', 'ports']));
  def('StorageEvent', evClass('storage',
      ['key', 'oldValue', 'newValue', 'url', 'storageArea']));
  def('ErrorEvent', evClass('error',
      ['message', 'filename', 'lineno', 'colno', 'error']));
  def('CloseEvent', evClass('close', ['wasClean', 'code', 'reason']));
  /* ProgressEvent is the one of these the ENGINE does hand out -- XHR fires
   * progress/load/error/abort -- but there was no interface object, so a page
   * that synthesises one of its own hit a ReferenceError. Both places that
   * did are fetch shims that re-dispatch an upload/download event they built
   * themselves: github's asset bundle (an unhandled rejection, twice per
   * load) and ebay's. */
  def('ProgressEvent', evClass('progress',
      ['lengthComputable', 'loaded', 'total']));
})
