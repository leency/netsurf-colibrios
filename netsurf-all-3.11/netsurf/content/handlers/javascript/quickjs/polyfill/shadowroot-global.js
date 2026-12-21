/* ---- the ShadowRoot global ------------------------------------------ *
 *
 * A shadow root here is a <template shadowrootmode> element, so there is
 * no constructor to expose and no prototype anything is really an instance
 * of. But `x instanceof ShadowRoot` is how a library decides whether the
 * root it walked up to is a shadow root or the document -- and with the
 * name missing entirely that is a ReferenceError, not a false, so the
 * whole function goes down with it. (`node.getRootNode() instanceof
 * ShadowRoot` is the shape; it is in every modern component base class.)
 *
 * So: a constructor that refuses to construct, as the real one does, with
 * an instanceof that answers the question actually being asked. */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn;

  if (typeof global.ShadowRoot === 'function') {
    return;
  }

  var ShadowRootCtor = function ShadowRoot() {
    throw new TypeError('Illegal constructor');
  };

  ShadowRootCtor.prototype = Object.create(
    (typeof DocumentFragment === 'function' && DocumentFragment.prototype) ?
      DocumentFragment.prototype :
      (typeof Node === 'function' && Node.prototype) ?
        Node.prototype : Object.prototype
  );
  defOn(ShadowRootCtor.prototype, 'constructor', ShadowRootCtor);

  /* innerHTML on the PROTOTYPE as well as on each root.
   *
   * equipShadowRoot() defines a working innerHTML straight onto every
   * wrapper it hands out, which is what page code touching
   * `root.innerHTML` uses and what shadows this one. But a library that
   * intercepts DOM writes reaches for the interface's own accessor --
   * Object.getOwnPropertyDescriptor(ShadowRoot.prototype, 'innerHTML')
   * and then d.get/d.set.call(root) -- and found nothing here at all.
   *
   * The wrapper's link back to the <template> holding the content is
   * spelled out rather than shared, exactly as isShadowRoot() above
   * spells it: that key lives in the other closure. */
  try {
    Object.defineProperty(ShadowRootCtor.prototype, 'innerHTML', {
      configurable: true,
      get: function () {
        var t = this ? this.__ns_shadow_tmpl : null;

        try {
          return t ? t.innerHTML : '';
        } catch (e) {
          return '';
        }
      },
      set: function (v) {
        var t = this ? this.__ns_shadow_tmpl : null;

        try {
          if (t) {
            t.innerHTML = v;
          }
        } catch (e) { /* - */ }
      }
    });
  } catch (ignored) {
  }

  function isShadowRoot(o) {
    if (!o) {
      return false;
    }
    /* The object script is handed for a shadow root is a WRAPPER over the
     * <template> that holds the content (see equipShadowRoot below); the
     * key is spelled out rather than shared because that lives in another
     * closure. The bare template still answers true: a declarative root
     * that no script has reached yet has no wrapper. */
    if (o.__ns_shadow_tmpl) {
      return true;
    }
    /* The raw content fragment, reached by `node.parentNode` from
     * shadow content; contentOf() in the attachShadow section stamps it
     * with the template it belongs to, and gives it `host`. */
    if (o.nodeType === 11 && o.__ns_shadow_frag_root) {
      return true;
    }
    return o.nodeType === 1 &&
      String(o.nodeName).toUpperCase() === 'TEMPLATE' &&
      typeof o.hasAttribute === 'function' &&
      o.hasAttribute('shadowrootmode');
  }

  if (typeof Symbol === 'function' && Symbol.hasInstance) {
    try {
      Object.defineProperty(ShadowRootCtor, Symbol.hasInstance, {
        value: isShadowRoot, configurable: true
      });
    } catch (ignored) {
    }
  }

  defOn(global, 'ShadowRoot', ShadowRootCtor);
})
