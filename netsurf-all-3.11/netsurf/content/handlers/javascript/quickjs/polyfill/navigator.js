/* ---- navigator additions ------------------------------------------- *
 * Values, not capabilities: each one is a fact about this browser that
 * we can state truthfully. APIs we do not implement (mediaDevices,
 * connection, userAgentData) stay absent on purpose -- a missing name
 * is what feature detection is written against. (permissions is present
 * after all, next to geolocation further down: every answer it gives is
 * "denied", which is the truth about each API it can be asked about.)
 */
(function (global, nsk) {
  "use strict";
  var markNative = nsk.markNative, nsHostProto = nsk.nsHostProto;

  var nav = global.navigator;

  /* On Navigator.prototype, as a native-looking accessor, where a real
   * browser has them. An own property on the instance is visible to
   * Object.getOwnPropertyNames(navigator), which is [] in Firefox and
   * Chromium, and BotGuard (youtube.com, 2026-09-15) reads exactly that.
   * The getters close over constants only, so sharing the prototype
   * between documents of one heap is harmless. */
  var navProto = nav ? nsHostProto(nav) : null;

  function navDef(name, value) {
    if (!nav || nav[name] !== undefined) {
      return;
    }
    var getter = markNative(function () { return value; });
    try {
      Object.defineProperty(getter, 'name', { value: 'get ' + name });
    } catch (e0) { }
    try {
      Object.defineProperty(navProto || nav, name,
                            { get: getter, configurable: true,
                              enumerable: true });
    } catch (e) {
      try { nav[name] = value; } catch (e2) { }
    }
  }

  /* No touch input reaches us, so the spec's own default is the
   * accurate answer. */
  navDef('maxTouchPoints', 0);
  /* JavaScript runs on one thread here and there is no Worker to put
   * on a second, so one logical processor is what a script can use. */
  navDef('hardwareConcurrency', 1);
  /* Not under WebDriver. Bot detection reads this and treats undefined
   * as suspicious. */
  navDef('webdriver', false);
  /* Firefox has it (and Chromium does not): "unspecified" is what it
   * answers when the user never set the Do Not Track preference, which
   * is our case -- we send no DNT header either. */
  navDef('doNotTrack', 'unspecified');

  /* sendBeacon: a small POST that the page does not wait for. Used for
   * analytics and error reporting -- Google's bundle calls it sixteen
   * times, and a missing one makes it take slower paths.
   *
   * Deviation: the spec keeps the request alive past document unload,
   * which needs fetch-level keepalive we do not have. Ours is an
   * ordinary asynchronous POST, so a beacon sent from an unload
   * handler may not complete. Everything else -- returns false when
   * the request cannot be queued, never throws, never blocks -- holds.
   */
  if (nav && typeof nav.sendBeacon !== 'function' &&
      typeof global.XMLHttpRequest === 'function') {
    try {
      var beaconImpl = function (url, data) {
        var xhr;

        if (url === undefined) {
          throw new TypeError('sendBeacon requires a URL');
        }
        try {
          xhr = new global.XMLHttpRequest();
          xhr.open('POST', String(url));
          /* A beacon is credentialed by definition. */
          xhr.withCredentials = true;
          xhr.send(data === undefined || data === null ? '' : data);
          return true;
        } catch (e) {
          return false;
        }
      };
      /* The method sits on Navigator.prototype, where browsers have it
       * (an own one shows in Object.getOwnPropertyNames(navigator)); the
       * realm's implementation, which needs this realm's XMLHttpRequest,
       * is kept on the navigator under a \x01-prefixed key that the
       * engine leaves out of every listing. */
      Object.defineProperty(nav, '\x01\x01NSK_sendBeacon',
                            { value: beaconImpl, configurable: true,
                              writable: true });
      var sendBeacon = markNative(function sendBeacon(url, data) {
        var impl = this ? this['\x01\x01NSK_sendBeacon'] : undefined;

        /* A same-origin frame borrows its parent's heap and finds this
         * method already on the shared prototype, so its own navigator
         * never got an implementation: it sends through the realm that
         * installed the method, which outlives the frame. */
        if (typeof impl !== 'function') {
          impl = beaconImpl;
        }
        return impl(url, data);
      });
      try {
        Object.defineProperty(nsHostProto(nav),
                              'sendBeacon',
                              { value: sendBeacon, configurable: true,
                                writable: true, enumerable: true });
      } catch (e3) {
        nav.sendBeacon = beaconImpl;
      }
    } catch (e) { }
  }
})
