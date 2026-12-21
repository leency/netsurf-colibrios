/* ---- DOM conveniences -------------------------------------------- *
 * These add missing methods to native prototypes, so they go through
 * defOn/section for the same reason the XHR fixup above does. */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn;

  if (typeof NodeList === 'function' && !NodeList.prototype.forEach) {
    defOn(NodeList.prototype, 'forEach', function (cb, thisArg) {
      for (var i = 0; i < this.length; i++) {
        cb.call(thisArg, this.item(i), i, this);
      }
    });
  }

  if (typeof HTMLCollection === 'function' &&
      !HTMLCollection.prototype.forEach) {
    defOn(HTMLCollection.prototype, 'forEach', function (cb, thisArg) {
      for (var i = 0; i < this.length; i++) {
        cb.call(thisArg, this.item(i), i, this);
      }
    });
  }

  if (typeof Element !== 'function') {
    return;
  }

  /* matches() by selecting from the document and looking for ourselves.
   * Node objects are memoised by the binding layer, so identity holds. */
  if (!Element.prototype.matches) {
    defOn(Element.prototype, 'matches', function (selector) {
      var root = this.ownerDocument || global.document;
      var list;

      if (!root) {
        return false;
      }
      try {
        list = root.querySelectorAll(selector);
      } catch (e) {
        return false;
      }
      /* Indexed, not item(): querySelectorAll hands back a plain array. */
      for (var i = 0; i < list.length; i++) {
        if (list[i] === this) {
          return true;
        }
      }
      return false;
    });
  }

  if (!Element.prototype.closest) {
    defOn(Element.prototype, 'closest', function (selector) {
      var node = this;

      while (node && node.nodeType === 1) {
        if (node.matches(selector)) {
          return node;
        }
        node = node.parentNode;
      }
      return null;
    });
  }

  if (!Element.prototype.remove) {
    defOn(Element.prototype, 'remove', function () {
      if (this.parentNode) {
        this.parentNode.removeChild(this);
      }
    });
  }
})
