/* ---- interface objects published from here ------------------------- *
 * An interface whose constructor is not for scripts: `new X()` throws as
 * it does in Firefox, the prototype chains where the IDL says, and
 * Object.prototype.toString names it. Accessors and operations go on the
 * prototype, enumerable, where WebIDL puts them -- never as own properties
 * of an instance, which Object.getOwnPropertyNames would list (Firefox
 * lists none, and BotGuard on youtube.com reads exactly that).
 *
 * Internal state sits under a \x01-prefixed key, which the engine leaves
 * out of every listing; an object without it is not an instance, and an
 * accessor called on one throws the way a WebIDL receiver check does. */
(function (global, nsk) {
  "use strict";
  var markNative = nsk.markNative, nsHostProto = nsk.nsHostProto;

  var nsInterfaceProto = function (ctor, proto, name) {
    try {
      Object.defineProperty(proto, 'constructor',
                            { value: ctor, writable: true, configurable: true });
    } catch (e) { }
    if (typeof Symbol === 'function' && Symbol.toStringTag) {
      try {
        Object.defineProperty(proto, Symbol.toStringTag,
                              { value: name, configurable: true });
      } catch (e2) { }
    }
  };

  var nsIllegalInterface = function (name, parentProto) {
    var ctor = function () {
      throw new TypeError('Illegal constructor.');
    };
    var proto = Object.create(parentProto || Object.prototype);

    try {
      Object.defineProperty(ctor, 'name', { value: name, configurable: true });
    } catch (e) { }
    ctor.prototype = proto;
    nsInterfaceProto(ctor, proto, name);
    return ctor;
  };

  var nsProtoGetter = function (proto, name, fn) {
    markNative(fn);
    try {
      Object.defineProperty(fn, 'name',
                            { value: 'get ' + name, configurable: true });
    } catch (e) { }
    try {
      Object.defineProperty(proto, name,
                            { get: fn, enumerable: true, configurable: true });
    } catch (e2) { }
  };

  var nsProtoMethod = function (proto, name, fn, length) {
    markNative(fn);
    try {
      Object.defineProperty(fn, 'name', { value: name, configurable: true });
      if (length !== undefined) {
        Object.defineProperty(fn, 'length',
                              { value: length, configurable: true });
      }
    } catch (e) { }
    try {
      Object.defineProperty(proto, name, { value: fn, writable: true,
                                           enumerable: true,
                                           configurable: true });
    } catch (e2) { }
  };

  /* A WebIDL constant: on the interface object and its prototype alike. */
  var nsProtoConst = function (ctor, name, value) {
    try {
      Object.defineProperty(ctor, name, { value: value, enumerable: true });
      Object.defineProperty(ctor.prototype, name,
                            { value: value, enumerable: true });
    } catch (e) { }
  };

  var nsSlot = function (obj, key, member, iface) {
    var s = (obj !== null && obj !== undefined) ? obj[key] : undefined;

    if (s === undefined) {
      throw new TypeError("'" + member + "' called on an object that " +
                          'does not implement interface ' + iface + '.');
    }
    return s;
  };

  /* A per-realm navigator member, served by an accessor on
   * Navigator.prototype the way locks and serviceWorker are: the instance
   * sits under a \x01-prefixed key on this navigator, and a frame on a
   * borrowed heap, which has none of its own, shares the installer's. */
  var nsNavAccessor = function (nav, name, value) {
    var key = '\x01\x01NSK_' + name;
    var proto = nsHostProto(nav);

    try {
      Object.defineProperty(nav, key, { value: value, configurable: true,
                                        writable: true });
    } catch (e2) { }
    nsProtoGetter(proto, name, function () {
      return (this && this[key]) || value;
    });
  };

  return { nsIllegalInterface: nsIllegalInterface,
           nsInterfaceProto: nsInterfaceProto, nsNavAccessor: nsNavAccessor,
           nsProtoConst: nsProtoConst, nsProtoGetter: nsProtoGetter,
           nsProtoMethod: nsProtoMethod, nsSlot: nsSlot };
})
