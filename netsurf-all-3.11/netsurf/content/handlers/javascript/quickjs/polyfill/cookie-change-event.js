/* ---- CookieChangeEvent --------------------------------------------------
 *
 * The Cookie Store API is not implemented here, so nothing ever fires one
 * of these -- but the INTERFACE is read at load time all the same. The
 * descriptor sweep in tests/idldesc.html (extracted from vimeo.com's
 * consent bundle) asks for `changed` and `deleted` off the prototype and
 * dereferences the getter immediately, so a missing interface object is a
 * ReferenceError and a missing accessor a TypeError, either of which takes
 * the whole consent module down before it decides anything.
 *
 * Unlike the evClass() events above, the two list attributes have to be
 * real accessors ON THE PROTOTYPE: the point of that idiom is calling
 * d.get.call(event), which a per-instance data property never satisfies.
 * So the values live in one hidden slot and the accessors read it.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, defOn = nsk.defOn;

  if (typeof global.CookieChangeEvent === 'function') {
    return;
  }

  var SLOT = '__ns_cookie_lists';
  var proto = null;

  function lists(o) {
    return (o && o[SLOT]) ? o[SLOT] : null;
  }

  function defineList(name) {
    try {
      Object.defineProperty(proto, name, {
        configurable: true,
        get: function () {
          var s = lists(this);

          return s && s[name] ? s[name] : [];
        }
      });
    } catch (e) { /* - */ }
  }

  function classProto() {
    if (proto !== null) {
      return proto;
    }
    proto = (global.Event && global.Event.prototype) ?
      Object.create(global.Event.prototype) : {};
    defineList('changed');
    defineList('deleted');
    try {
      Object.defineProperty(proto, 'constructor',
                            { value: C, writable: true,
                              configurable: true });
    } catch (e) { /* - */ }
    return proto;
  }

  /* A sequence<CookieListItem> copied out of the init dictionary, so the
   * caller's array cannot be aliased into the event and no two events
   * share one empty list. */
  function toList(v) {
    var out = [], i;

    if (v && typeof v !== 'string' && typeof v.length === 'number') {
      for (i = 0; i < v.length; i++) {
        out.push(v[i]);
      }
    }
    return out;
  }

  /* Built on a real Event where there is a document to build one from --
   * EventTarget::dispatchEvent refuses anything that is not one -- and on
   * a plain object otherwise, the same two-step evClass() uses. */
  var C = function CookieChangeEvent(type, init) {
    var t = type === undefined ? 'change' : String(type);
    var doc = global.document;
    var ev = null;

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
      defOn(ev, 'type', t);
      defOn(ev, 'bubbles', !!(init && init.bubbles));
      defOn(ev, 'cancelable', !!(init && init.cancelable));
      defOn(ev, 'defaultPrevented', false);
      defOn(ev, 'isTrusted', false);
      defOn(ev, 'target', null);
      defOn(ev, 'currentTarget', null);
      defOn(ev, 'timeStamp', Date.now());
    }

    try {
      Object.defineProperty(ev, SLOT, {
        configurable: true,
        value: { changed: toList(init && init.changed),
                 deleted: toList(init && init.deleted) }
      });
    } catch (e) {
      ev[SLOT] = { changed: toList(init && init.changed),
                   deleted: toList(init && init.deleted) };
    }

    return ev;
  };

  /* Same deferral evClass() uses: the prototype must not be built until
   * generics.js has finished replacing global.Event. A function's own
   * `prototype` is not configurable everywhere, so fall back to building
   * it now rather than leaving the class without one. */
  try {
    Object.defineProperty(C, 'prototype', {
      get: classProto, configurable: true
    });
  } catch (e) {
    C.prototype = classProto();
  }

  def('CookieChangeEvent', C);
})
