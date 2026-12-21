/* CSSStyleDeclaration is iterable per CSSOM (it has an indexed getter),
 * yielding the property names. chatgpt's answer runtime reconciles a
 * streamed element with `new Set([...e.style, ...t.style])`; without this
 * the spread threw "value is not iterable" inside the presentation flush
 * and the final frame of every streamed answer was lost -- the reply
 * stopped mid-sentence. */
(function (global, nsk) {
  "use strict";
  var warn = nsk.warn;

  (function installStyleIterator() {
    var proto;

    if (typeof CSSStyleDeclaration === 'undefined' ||
        typeof Symbol !== 'function' || !Symbol.iterator) {
      return;
    }
    proto = CSSStyleDeclaration.prototype;
    if (!proto || typeof proto[Symbol.iterator] === 'function') {
      return;
    }
    Object.defineProperty(proto, Symbol.iterator, {
      configurable: true,
      writable: true,
      value: function () {
        var self = this, i = 0;
        var it = {
          next: function () {
            if (i < self.length) {
              return { value: self.item(i++), done: false };
            }
            return { value: undefined, done: true };
          }
        };
        it[Symbol.iterator] = function () { return it; };
        return it;
      }
    });
  })();

  (function installStyleProperties() {
    var proto, names, i;

    if (typeof CSSStyleDeclaration === 'undefined') {
      return;
    }

    /* The binding's prototype, taken off a real declaration: from the
     * second document of a heap on, CSSStyleDeclaration.prototype is the
     * bare CSSOM layer the CSSStyleProperties split below put over it, with
     * no property list -- cs.boxSizing was undefined there, and jQuery's
     * height() folded board.kolibrios.org's footer into an open menu. */
    proto = CSSStyleDeclaration.prototype;
    try {
      proto = Object.getPrototypeOf(
        global.document.createElement('div').style) || proto;
    } catch (e) { }

    /* The prototypes are created once per heap, i.e. once per browser
     * window, while this file runs once per document. The first document
     * installs the accessors on the shared prototype and every later one
     * finds them already there -- so an absent property list is only a
     * fault on the very first pass. INSTALLED records that pass; without
     * it the second document in a window warns about a list it consumed
     * itself, which reads as "no CSS properties in element.style" and is
     * exactly wrong. */
    var INSTALLED = '\x01\x01NSK_styleProps';

    if (proto && proto[INSTALLED]) {
      return;
    }

    names = proto ? proto.__propertyNames : null;

    if (!names || !names.length) {
      warn('CSSStyleDeclaration has no property list; ' +
           'element.style will only carry what the IDL names');
      return;
    }

    /* `background-color` -> `backgroundColor`, and the vendor form
     * `-webkit-mask-image` -> `WebkitMaskImage`. CSSOM capitalises the
     * leading segment of a prefixed property, which is why the dashed
     * spelling cannot simply be lowercased. */
    function camel(name) {
      return name.replace(/-([a-z])/g, function (m, c) {
        return c.toUpperCase();
      });
    }

    /* ...and a `-webkit-` property has a SECOND spelling with a small w
     * (CSSOM calls it the webkit-cased attribute name), which is the one
     * Firefox reports as the property's DOM name and the one jQuery's
     * vendor-prefix probe looks for. Both exist in every browser. */
    function webkitCased(name) {
      if (name.indexOf('-webkit-') !== 0) {
        return null;
      }
      return camel(name.substring(1));
    }

    function install(name, cssName) {
      /* Something already here is either the generated cssFloat/cssText or
       * a property the IDL names outright; the generated ones are not
       * configurable and redefining would throw. */
      if (Object.getOwnPropertyDescriptor(proto, name)) {
        return;
      }

      try {
        Object.defineProperty(proto, name, {
          get: function () {
            return this.getPropertyValue(cssName);
          },
          set: function (value) {
            /* CSSOM: assigning null is assigning the empty string, which
             * removes the declaration. setProperty() drops anything the
             * parser will not take, so no check is needed here. */
            this.setProperty(cssName, value === null ? '' : String(value));
          },
          enumerable: true,
          configurable: true
        });
      } catch (e) {
        /* One property failing to install must not cost the rest. */
      }
    }

    for (i = 0; i < names.length; i++) {
      var cssName = names[i];
      var jsName = camel(cssName);

      /* The CSS spelling is a valid property name too: CSSOM defines it
       * for dashed attributes, and `style['background-color']` is common
       * in code that builds property names at runtime. */
      install(cssName, cssName);
      if (jsName !== cssName) {
        install(jsName, cssName);
      }
      var wkName = webkitCased(cssName);

      if (wkName !== null && wkName !== jsName) {
        install(wkName, cssName);
      }
    }

    /* `float` is a reserved word in the languages CSSOM was written for, so
     * the IDL attribute is `cssFloat`. The binding defines it; this is the
     * assertion that it did, since the generic loop cannot produce it. */
    if (!Object.getOwnPropertyDescriptor(proto, 'cssFloat')) {
      install('cssFloat', 'float');
    }

    /* The list itself must go: JS_SetPropertyStr (CSSStyleDeclaration.bnd)
     * leaves it enumerable, so
     * a `for (p in element.style)` -- which is how a fair amount of feature
     * detection enumerates CSSOM -- would otherwise report a property named
     * `__propertyNames`. The marker replacing it is non-enumerable for the
     * same reason. */
    try {
      Object.defineProperty(proto, INSTALLED, {
        value: true,
        enumerable: false,
        writable: false,
        configurable: true
      });
    } catch (e) { }

    try {
      delete proto.__propertyNames;
    } catch (e) { }
  }());
})
