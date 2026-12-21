/* activeElement across shadow roots. The core reports the focused node
 * itself; a document must see it retargeted to the outermost host, and
 * a shadow root must see the node inside it (Monaco checks that its
 * context menu, focused inside a shadow root, still has focus -- with
 * the raw node on the document it decided it had lost it and closed). */
(function (global, nsk) {
  "use strict";

  var D = typeof Document === 'function' &&
      Object.getOwnPropertyDescriptor(Document.prototype, 'activeElement');
  var raw = D && D.get;

  if (!raw) {
    return;
  }
  function hostOf(n) {
    var t = n, tmpl;

    while (t && t.parentNode) {
      t = t.parentNode;
    }
    tmpl = (t && t.nodeType === 11) ? t.__ns_shadow_frag_root : null;
    if (tmpl && tmpl.__ns_shadow_tmpl) {
      tmpl = tmpl.__ns_shadow_tmpl;
    }
    return tmpl ? tmpl.parentNode : null;
  }
  Object.defineProperty(Document.prototype, 'activeElement', {
    configurable: true, enumerable: !!D.enumerable,
    get: function () {
      var n = raw.call(this), h;

      while (n && (h = hostOf(n))) {
        n = h;
      }
      return n;
    }
  });
  if (typeof ShadowRoot === 'function' && ShadowRoot.prototype) {
    Object.defineProperty(ShadowRoot.prototype, 'activeElement', {
      configurable: true,
      get: function () {
        var t = this.__ns_shadow_tmpl || null;
        var host = this.host || (t && t.parentNode) || null;
        var doc = host && host.ownerDocument;
        var n = doc ? raw.call(doc) : null, h;

        while (n) {
          h = hostOf(n);
          if (!h) {
            return null;
          }
          if (h === host) {
            return n;
          }
          n = h;
        }
        return null;
      }
    });
  }
})
