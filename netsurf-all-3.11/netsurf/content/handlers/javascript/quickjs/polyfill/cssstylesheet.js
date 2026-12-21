/* ---- new CSSStyleSheet() ------------------------------------------ *
 *
 * The native class is backed by a <style> node and cannot be constructed.
 * GitHub's lazyDefine() checks every selector-keyed lazy element with
 * `new CSSStyleSheet().insertRule(sel + "{}")`, so each of them was
 * dropped. A constructed sheet gets insertRule/deleteRule/cssRules, the
 * selector checked by querySelector. No replace/replaceSync and no
 * adoptedStyleSheets: code that would adopt it keeps using <style>. */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn;

  var Native = global.CSSStyleSheet;
  var probe = null;

  if (typeof Native !== 'function' || !Native.prototype) {
    return;
  }

  function syntax(text) {
    return new DOMException("Failed to parse the rule '" + text + "'",
                            'SyntaxError');
  }

  function check(text) {
    var b = text.indexOf('{');
    var sel;

    if (b < 0 || text.lastIndexOf('}') < b) {
      throw syntax(text);
    }
    sel = text.slice(0, b).trim();
    if (sel === '') {
      throw syntax(text);
    }
    if (sel.charAt(0) === '@') {
      return '';
    }
    try {
      if (probe === null) {
        probe = global.document.createDocumentFragment();
      }
      probe.querySelector(sel);
    } catch (e) {
      throw syntax(text);
    }
    return sel;
  }

  function own(o, name, value) {
    Object.defineProperty(o, name, {
      value: value, writable: true, configurable: true
    });
  }

  var Ctor = function CSSStyleSheet() {
    var self = this;
    var rules = [];

    if (!(self instanceof Ctor)) {
      throw new TypeError("Failed to construct 'CSSStyleSheet': " +
                          "Please use the 'new' operator");
    }
    own(rules, 'item', function (i) { return rules[i] || null; });
    Object.defineProperty(self, 'cssRules', {
      get: function () { return rules; }, configurable: true
    });
    own(self, 'insertRule', function (text, index) {
      var sel;

      text = String(text);
      index = (index === undefined) ? 0 : (index >>> 0);
      if (index > rules.length) {
        throw new DOMException('index out of range', 'IndexSizeError');
      }
      sel = check(text);
      rules.splice(index, 0, {
        type: sel ? 1 : 0, cssText: text, selectorText: sel,
        parentStyleSheet: self, parentRule: null
      });
      return index;
    });
    own(self, 'deleteRule', function (index) {
      index = index >>> 0;
      if (index >= rules.length) {
        throw new DOMException('index out of range', 'IndexSizeError');
      }
      rules.splice(index, 1);
    });
    own(self, 'disabled', false);
    own(self, 'media', { mediaText: '', length: 0 });
    own(self, 'ownerNode', null);
    own(self, 'ownerRule', null);
    own(self, 'parentStyleSheet', null);
    own(self, 'href', null);
    own(self, 'title', null);
    own(self, 'type', 'text/css');
  };

  Ctor.prototype = Native.prototype;
  defOn(Native.prototype, 'constructor', Ctor);
  defOn(global, 'CSSStyleSheet', Ctor);
})
