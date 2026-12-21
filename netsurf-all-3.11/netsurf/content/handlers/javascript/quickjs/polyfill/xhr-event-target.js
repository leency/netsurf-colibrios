/* XMLHttpRequestEventTarget / XMLHttpRequestUpload -- the ancestor
 * interfaces the XHR spec puts above XMLHttpRequest. The binding
 * publishes only XMLHttpRequest itself, and a bare mention of the
 * ancestor is a ReferenceError that kills the whole script: an inline
 * script on notebookcheck.com (html-load's loader stage) died exactly
 * there. Splice a real intermediate prototype in, so `typeof` answers,
 * `xhr instanceof XMLHttpRequestEventTarget` is true, and a plain
 * object is not. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, warn = nsk.warn;

  try {
    if (typeof global.XMLHttpRequest === 'function' &&
        typeof global.XMLHttpRequestEventTarget === 'undefined' &&
        global.XMLHttpRequest.prototype) {
      var xhrProto = global.XMLHttpRequest.prototype;
      var XHRET = function XMLHttpRequestEventTarget() {
        throw new TypeError('Illegal constructor');
      };
      /* XMLHttpRequest.prototype was one object per HEAP under the Duktape
       * bridge (the DOM prototypes were made once and every document shared
       * them), so whatever was spliced above it was shared too. A fresh etProto per document put
       * a NEW link into that chain on every navigation, each holding its
       * own document's XHRET as `constructor` -- and a function pins its
       * realm, so every navigated-away document's whole JS realm stayed
       * alive: 233 documents, realms=234 (JSREALM, 2026-09-06), found by
       * the JSPATH walk in quickjs-ng/realmdump.inc. The previous
       * document's splice is recognised by the marker and reused; only
       * `constructor` is repointed, so the shared object ever holds one
       * live realm and never a dead one. The method move below stays
       * idempotent: the prototype restore puts them back on xhrProto
       * before each document, and this moves them again. */
      var etKey = '__nsXHREventTargetProto';
      var above = Object.getPrototypeOf(xhrProto);
      var spliced = above !== null &&
                    Object.prototype.hasOwnProperty.call(above, etKey);
      var etProto = spliced ? above : Object.create(above);
      Object.defineProperty(etProto, 'constructor', {
        value: XHRET, writable: true, configurable: true
      });
      if (!spliced) {
        Object.defineProperty(etProto, etKey, { value: true });
      }
      XHRET.prototype = etProto;

      /* The event-target methods MOVE here; they do not merely get
       * inherited past. The spec has them on this interface, and zone.js
       * (every Angular app) reads them off exactly this prototype:
       *
       *	patchEventTarget(global, api, [XMLHttpRequestEventTarget.prototype])
       *
       * saving the originals as `proto[__zone_symbol__addEventListener]`,
       * and its XHR patch then fetches that symbol off
       * XMLHttpRequest.prototype and calls it to hook readystatechange.
       * With the methods left on XMLHttpRequest.prototype -- BELOW this
       * object -- there was nothing here for zone to patch, the symbol was
       * never written, and every XHR the app made died in scheduleTask with
       * "cannot read property 'call' of undefined". citi.com's Angular boot
       * never got its config: 64 repeats of that error, a Bootstrapper that
       * was never defined, and a URL the page then built as
       * "https://www.citi.comundefined/" (2026-09-04 sweep).
       *
       * They keep working unchanged: each one operates on `this`, which is
       * still the XHR. */
      ['addEventListener', 'removeEventListener', 'dispatchEvent'].forEach(
        function (k) {
          var d = Object.getOwnPropertyDescriptor(xhrProto, k);

          if (d === undefined) {
            return;
          }
          Object.defineProperty(etProto, k, d);
          if (d.configurable) {
            delete xhrProto[k];
          }
        });

      if (!spliced) {
        Object.setPrototypeOf(xhrProto, etProto);
      }
      def('XMLHttpRequestEventTarget', XHRET);

      if (typeof global.XMLHttpRequestUpload === 'undefined') {
        var XHRU = function XMLHttpRequestUpload() {
          throw new TypeError('Illegal constructor');
        };
        XHRU.prototype = Object.create(etProto);
        Object.defineProperty(XHRU.prototype, 'constructor', {
          value: XHRU, writable: true, configurable: true
        });
        def('XMLHttpRequestUpload', XHRU);
      }
    }
  } catch (exhret) {
    warn('XMLHttpRequestEventTarget splice failed: ' + describe(exhret));
  }
})
