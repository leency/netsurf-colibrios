/* ---- visualViewport ------------------------------------------------ *
 * The viewport actually shown to the user, which differs from the
 * layout viewport only under pinch zoom or an on-screen keyboard --
 * neither of which exists here, so the two coincide and scale is 1.
 * Sticky-header and dropdown-positioning code reads it and misplaces
 * elements when it is absent.
 *
 * resize is forwarded from the window, which is when these numbers
 * really do change; scroll fires for the same reason.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, section = nsk.section,
      warn = nsk.warn;

  if (!global.visualViewport && typeof global.addEventListener === 'function') {
    var vvListeners = { resize: [], scroll: [] };

    /* An interface, for the same reason MediaQueryList is one: a script
     * asking `'VisualViewport' in window` before reaching for
     * window.visualViewport was told no. */
    function VisualViewport() {
      this.onresize = null;
      this.onscroll = null;
      this.onscrollend = null;
    }
    VisualViewport.prototype = {
      constructor: VisualViewport,
      /* The visual viewport is never offset from the layout viewport
       * without zoom, and there is no zoom here. */
      offsetLeft: 0,
      offsetTop: 0,
      scale: 1,
      addEventListener: function (type, fn) {
        if (vvListeners[type] && typeof fn === 'function' &&
            vvListeners[type].indexOf(fn) === -1) {
          vvListeners[type].push(fn);
        }
      },
      removeEventListener: function (type, fn) {
        var i;
        if (vvListeners[type] && (i = vvListeners[type].indexOf(fn)) !== -1) {
          vvListeners[type].splice(i, 1);
        }
      },
      dispatchEvent: function () { return true; }
    };

    def('VisualViewport', VisualViewport);

    var visualViewport = new VisualViewport();

    (function () {
      function live(name, get) {
        try {
          Object.defineProperty(VisualViewport.prototype, name,
                                { get: get, configurable: true });
        } catch (e) {
          visualViewport[name] = get();
        }
      }
      live('width', function () { return global.innerWidth; });
      live('height', function () { return global.innerHeight; });
      live('pageLeft', function () { return global.scrollX || 0; });
      live('pageTop', function () { return global.scrollY || 0; });
    }());

    def('visualViewport', visualViewport);

    section(function () {
      function forward(type) {
        global.addEventListener(type, function () {
          var list = vvListeners[type].slice();
          var evt = { type: type, target: visualViewport,
                      currentTarget: visualViewport };
          var i;

          if (typeof visualViewport['on' + type] === 'function') {
            try {
              visualViewport['on' + type].call(visualViewport, evt);
            } catch (e) {
              warn('visualViewport on' + type + ' threw: ' + describe(e));
            }
          }
          for (i = 0; i < list.length; i++) {
            try {
              list[i].call(visualViewport, evt);
            } catch (e) {
              warn('visualViewport ' + type + ' listener threw: ' +
                   describe(e));
            }
          }
        });
      }
      forward('resize');
      forward('scroll');
    });
  }
})
