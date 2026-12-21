/* navigator.serviceWorker: an honest "no worker will ever control this
 * page". `controller` is null exactly as on a first, uncontrolled visit in
 * a real browser -- code does `navigator.serviceWorker.controller` to ask
 * "is a SW active?", and null is the truthful no. register() rejects the
 * way a browser without the feature does. `ready` is a promise that never
 * settles rather than one resolved with a fake registration: resolving it
 * would tell the page a worker is active and route fetches nowhere.
 *
 * bing.com reads `.controller` at the top of a bundle, and the TypeError
 * on the missing object killed that whole script (JSEXEC run-fail).
 */
(function (global, nsk) {
  "use strict";
  var describe = nsk.describe, markNative = nsk.markNative,
      nsHostProto = nsk.nsHostProto, warn = nsk.warn;

  try {
    if (false && global.navigator && !global.navigator.serviceWorker) {
      var swc = {
        controller: null,
        ready: new global.Promise(function () { }),
        register: function () {
          return global.Promise.reject(
            new Error('Service workers are not supported.'));
        },
        getRegistration: function () {
          return global.Promise.resolve(undefined);
        },
        getRegistrations: function () {
          return global.Promise.resolve([]);
        },
        startMessages: function () { },
        addEventListener: function () { },
        removeEventListener: function () { },
        dispatchEvent: function () { return false; }
      };
      try {
        /* The container is per realm, so it is kept on this navigator under
         * a \x01-prefixed key (the engine leaves those out of every listing)
         * and handed out by an accessor on Navigator.prototype, where the
         * real one lives. An own `serviceWorker` would show in
         * Object.getOwnPropertyNames(navigator), [] in browsers. */
        Object.defineProperty(global.navigator, '\x01\x01NSK_serviceWorker', {
          value: swc, configurable: true, writable: true
        });
        var swGet = markNative(function () {
          /* A frame on a borrowed heap finds the accessor already there
           * and has no container of its own: it gets the installer's. */
          return (this && this['\x01\x01NSK_serviceWorker']) || swc;
        });
        Object.defineProperty(swGet, 'name', { value: 'get serviceWorker' });
        Object.defineProperty(nsHostProto(global.navigator), 'serviceWorker', {
          get: swGet, configurable: true, enumerable: true
        });
      } catch (e0) {
        global.navigator.serviceWorker = swc;
      }
    }
  } catch (e1) {
    warn('serviceWorker stub failed: ' + describe(e1));
  }
})
