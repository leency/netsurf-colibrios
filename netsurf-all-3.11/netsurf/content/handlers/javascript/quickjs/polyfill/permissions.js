/* navigator.permissions, as Firefox 153 has it.
 *
 * The states are Firefox's own for a profile that was never asked (see
 * KNOWN below); the APIs behind them still refuse when actually used.
 * A name outside Firefox's PermissionName enum rejects with its
 * TypeError. No state ever changes, so `change` never fires.
 *
 * The Promise is the one captured at install: reading global.Promise at
 * call time is how a page's Promise polyfill once got into the scheduler
 * and hung every promise on the page (core-js). */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, markNative = nsk.markNative,
      nsIllegalInterface = nsk.nsIllegalInterface,
      nsNavAccessor = nsk.nsNavAccessor, nsProtoGetter = nsk.nsProtoGetter,
      nsProtoMethod = nsk.nsProtoMethod, nsSlot = nsk.nsSlot;

  var nav = global.navigator;
  var PromiseCtor = global.Promise;
  var NAME = '\x01\x01NSK_permName';
  var ONCHANGE = '\x01\x01NSK_onchange';
  /* Firefox 153's PermissionName values and the state it reports for
   * each on a fresh profile (read off the real browser, 2026-09-28):
   * "prompt" everywhere but the wake lock. Answering "denied" instead
   * made the pair Notification.permission "default" / notifications
   * "denied" -- an inconsistency no browser shows and a classic headless
   * tell, which google.com/search's BotGuard reads Permissions for. A
   * page that then asks gets the refusal from the API itself. */
  var KNOWN = {
    'geolocation': 'prompt', 'notifications': 'prompt', 'push': 'prompt',
    'persistent-storage': 'prompt', 'midi': 'prompt',
    'storage-access': 'prompt', 'camera': 'prompt',
    'microphone': 'prompt', 'screen-wake-lock': 'granted'
  };
  var etProto = (typeof global.EventTarget === 'function' &&
                 global.EventTarget.prototype) ?
      global.EventTarget.prototype : Object.prototype;
  var Permissions, PermissionStatus, get, set;

  if (!nav || typeof PromiseCtor !== 'function') {
    return;
  }

  Permissions = nsIllegalInterface('Permissions');
  PermissionStatus = nsIllegalInterface('PermissionStatus', etProto);

  nsProtoGetter(PermissionStatus.prototype, 'name', function () {
    return nsSlot(this, NAME, 'get name', 'PermissionStatus');
  });
  nsProtoGetter(PermissionStatus.prototype, 'state', function () {
    return KNOWN[nsSlot(this, NAME, 'get state', 'PermissionStatus')] ||
           'prompt';
  });

  get = markNative(function () {
    var h;

    nsSlot(this, NAME, 'get onchange', 'PermissionStatus');
    h = this[ONCHANGE];
    return h === undefined ? null : h;
  });
  set = markNative(function (v) {
    nsSlot(this, NAME, 'set onchange', 'PermissionStatus');
    try {
      Object.defineProperty(this, ONCHANGE, {
        value: (typeof v === 'function' ||
                (v !== null && typeof v === 'object')) ? v : null,
        writable: true, configurable: true
      });
    } catch (e) { }
  });
  try {
    Object.defineProperty(get, 'name', { value: 'get onchange' });
    Object.defineProperty(set, 'name', { value: 'set onchange' });
    Object.defineProperty(PermissionStatus.prototype, 'onchange',
                          { get: get, set: set, enumerable: true,
                            configurable: true });
  } catch (e) { }

  /* A real event target, so addEventListener('change') works: generics.js
   * makes `new EventTarget()` answer listeners from its own table. */
  function status(name) {
    var st = null;

    try {
      st = new global.EventTarget();
    } catch (e) { }
    if (st === null || typeof st !== 'object') {
      st = {};
    }
    Object.setPrototypeOf(st, PermissionStatus.prototype);
    Object.defineProperty(st, NAME, { value: name, configurable: true });
    return st;
  }

  nsProtoMethod(Permissions.prototype, 'query', function (descriptor) {
    var argc = arguments.length;

    return new PromiseCtor(function (resolve, reject) {
      var name;

      if (argc < 1) {
        reject(new TypeError('Permissions.query: At least 1 argument ' +
                             'required, but only 0 passed'));
        return;
      }
      if (descriptor !== undefined && descriptor !== null &&
          typeof descriptor !== 'object' &&
          typeof descriptor !== 'function') {
        reject(new TypeError("Permissions.query: Argument 1 can't be " +
                             'converted to a dictionary.'));
        return;
      }
      if (descriptor === undefined || descriptor === null ||
          descriptor.name === undefined) {
        reject(new TypeError("Permissions.query: Missing required 'name' " +
                             'member of PermissionDescriptor.'));
        return;
      }
      name = String(descriptor.name);
      if (!Object.prototype.hasOwnProperty.call(KNOWN, name)) {
        reject(new TypeError("'" + name + "' (value " +
                             "of 'name' member of PermissionDescriptor) " +
                             'is not a valid value for enumeration ' +
                             'PermissionName.'));
        return;
      }
      resolve(status(name));
    });
  }, 1);

  nsNavAccessor(nav, 'permissions', Object.create(Permissions.prototype));
  def('Permissions', Permissions);
  def('PermissionStatus', PermissionStatus);
})
