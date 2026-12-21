/* WebIDL constants live on BOTH the interface object and its prototype.
 * The C side does that for most bound interfaces -- Node.ELEMENT_NODE and Event.AT_TARGET are there -- but
 * not for all of them: XMLHttpRequest.DONE and MouseEvent.NONE came out
 * undefined while xhr.DONE and MouseEvent.prototype.NONE read fine. This
 * sweeps up whatever the C side missed, and covers the constructors
 * generics.js rebuilds in JS as well.
 *
 * Missing constants are not a cosmetic gap. The commonest completion test
 * on the web is
 *
 *     if (xhr.readyState === XMLHttpRequest.DONE) { ... }
 *
 * which against undefined is never true, so the callback body never runs
 * -- silently, because the request itself succeeded. Optimizely's SDK is
 * written that way, and every bbc.com article waits on that SDK becoming
 * ready before it sets up analytics and, downstream of that, its whole
 * video player.
 */
(function (global, nsk) {
  "use strict";
  var describe = nsk.describe, warn = nsk.warn;

  try {
    var ifaceNames = Object.getOwnPropertyNames(global);
    var isConstName = /^[A-Z][A-Z0-9_]*$/;

    for (var ifi = 0; ifi < ifaceNames.length; ifi++) {
      var ctor = null;
      var proto = null;

      try {
        ctor = global[ifaceNames[ifi]];
      } catch (eread) {
        continue;	/* a throwing getter on window is not an interface */
      }
      if (typeof ctor !== 'function') {
        continue;
      }
      try {
        proto = ctor.prototype;
      } catch (eproto) {
        continue;
      }
      if (proto === null || typeof proto !== 'object') {
        continue;
      }

      var constNames = Object.getOwnPropertyNames(proto);
      for (var ci = 0; ci < constNames.length; ci++) {
        var cn = constNames[ci];

        if (!isConstName.test(cn) || cn in ctor) {
          continue;
        }
        var cd = Object.getOwnPropertyDescriptor(proto, cn);
        if (!cd || typeof cd.value !== 'number') {
          continue;
        }
        try {
          Object.defineProperty(ctor, cn, {
            value: cd.value, writable: false,
            enumerable: true, configurable: true
          });
        } catch (edef) {
          /* a frozen interface object is not ours to fix */
        }
      }
    }
  } catch (econst) {
    warn('interface constant sweep failed: ' + describe(econst));
  }
})
