(function (global, nsk) {
  "use strict";
  var cssSupports = nsk.cssSupports, def = nsk.def, defOn = nsk.defOn;

  var CSS = global.CSS;

  /* The interface object is a function here, not a plain namespace
   * object; either is a valid place to hang the operation. */
  if (CSS === undefined || CSS === null ||
      (typeof CSS !== 'object' && typeof CSS !== 'function')) {
    CSS = {};
    def('CSS', CSS);
  }
  if (typeof CSS.supports !== 'function') {
    defOn(CSS, 'supports', cssSupports);
  }

  /* CSS.registerProperty() as an `@property` rule in a <style> of its
   * own: the CSS side already keeps a registry of those (customprops.c)
   * and gives var() the initial value. Sheets parsed before the call do
   * not see it. web.telegram.org/k refuses to start without the
   * function. */
  if (typeof CSS.registerProperty !== 'function') {
    var registered = {};

    defOn(CSS, 'registerProperty', function registerProperty(def) {
      var name, syntax, init, doc, st;

      if (!def || typeof def !== 'object' || def.name === undefined ||
          def.inherits === undefined) {
        throw new TypeError("Failed to execute 'registerProperty' on " +
                            "'CSS': required member is undefined.");
      }
      name = String(def.name);
      syntax = (def.syntax === undefined) ? '*' : String(def.syntax);
      init = (def.initialValue === undefined) ?
        undefined : String(def.initialValue);
      if (!/^--./.test(name)) {
        throw new DOMException('The name provided is not a valid ' +
                               'custom property name.', 'SyntaxError');
      }
      if (registered[name] === true) {
        throw new DOMException('The name provided has already been ' +
                               'registered.', 'InvalidModificationError');
      }
      if (syntax.trim() !== '*' && init === undefined) {
        throw new DOMException("An initial value must be provided if " +
                               "the syntax is not '*'", 'SyntaxError');
      }
      registered[name] = true;

      doc = global.document;
      if (!doc || typeof doc.createElement !== 'function' ||
          !/^--[A-Za-z0-9_-]+$/.test(name) ||
          /[{};]/.test(syntax + (init === undefined ? '' : init))) {
        return;
      }
      st = doc.createElement('style');
      st.textContent = '@property ' + name + '{syntax:' +
        JSON.stringify(syntax) + ';inherits:' + (def.inherits ? 'true' :
        'false') + (init === undefined ? '' : ';initial-value:' + init) +
        '}';
      (doc.head || doc.documentElement).appendChild(st);
    });
  }
})
