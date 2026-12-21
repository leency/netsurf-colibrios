/* ---- select[i] ------------------------------------------------------
 *
 * HTMLSelectElement has an indexed getter -- `sel[2]` is `sel.options[2]`
 * -- and html.idl declares it ("getter Element? item(unsigned long)"), but
 * nsgenbind emits nothing for an indexed getter, so only the named method
 * `sel.item(2)` answered and `sel[2]` was undefined.
 *
 * support.google.com's footer replaces every native <select> with its own
 * listbox widget, and the last step of building one labels it:
 *
 *     b += " (" + a.o[a.o.selectedIndex].innerText + ")"
 *
 * That threw "cannot read property 'innerText' of undefined" BEFORE the
 * widget was inserted and before the native select was hidden, so the page
 * was left with a bare <select> under the absolutely positioned "Language"
 * label -- the two drawn on top of each other.
 *
 * Indices cannot be own properties here (the option list changes and there
 * is no hook to follow it), so the lookup is served from the prototype
 * chain: a Proxy is spliced in just above HTMLSelectElement.prototype and
 * answers index keys out of the receiver's own item().
 *
 * The proxy's target is an empty object inheriting from the interface's
 * real parent prototype rather than that prototype itself. Identity is why:
 * `instanceof` walks the chain comparing objects, and with the parent
 * as the target `Object.getPrototypeOf(proxy)` would skip straight past it
 * -- a <select> would have stopped being an HTMLElement.
 */
(function (global, nsk) {
  "use strict";

  var C = global.HTMLSelectElement;
  var proto = (typeof C === 'function') ? C.prototype : null;
  var parent, shim;

  if (proto === null || typeof global.Proxy !== 'function' ||
      typeof global.Reflect !== 'object' ||
      typeof Object.setPrototypeOf !== 'function') {
    return;
  }

  parent = Object.getPrototypeOf(proto);
  if (parent === null || typeof proto.item !== 'function') {
    return;
  }

  /* HTMLSelectElement.prototype is shared by every document in the heap,
   * so the proxy the previous document spliced above it is still there.
   * Its traps are closures of THAT document's realm, whose global has
   * been stripped at navigation -- `global.Reflect` in them is undefined
   * and any lookup that fell through to it threw. And each document's
   * proxy chained onto the last one's, keeping every dead realm alive
   * (JSPATH, 2026-09-06). A proxy has no getPrototypeOf trap here, so
   * Object.getPrototypeOf() on it answers from its target without running
   * anything of the old realm: the real parent is one step further up
   * exactly when `parent` is not itself HTMLElement.prototype. Step over
   * it and re-splice, so the chain always holds one proxy, this
   * document's. */
  if (typeof global.HTMLElement === 'function' &&
      global.HTMLElement.prototype &&
      parent !== global.HTMLElement.prototype &&
      Object.getPrototypeOf(parent) === global.HTMLElement.prototype) {
    parent = global.HTMLElement.prototype;
  }
  /* Captured, not looked up per call: the trap must keep working with
   * whatever `global` becomes. */
  var R = global.Reflect;

  /* Array index, or -1. Only canonical decimal keys count: "01" and
   * "1.0" are ordinary property names, not indices. */
  function indexOf(key) {
    var n;

    if (typeof key !== 'string' || key === '' || key.charCodeAt(0) < 48 ||
        key.charCodeAt(0) > 57) {
      return -1;
    }
    n = +key;
    return (n >= 0 && n % 1 === 0 && String(n) === key) ? n : -1;
  }

  shim = Object.create(parent);

  Object.setPrototypeOf(proto, new global.Proxy(shim, {
    get: function (target, key, receiver) {
      var i = indexOf(key);

      if (i >= 0) {
        /* Past the end is undefined, whereas item() past the end is
         * null -- so the bound is checked here, as makeListProxy does
         * for a collection. */
        return (i < receiver.length) ? receiver.item(i) : undefined;
      }
      return R.get(target, key, receiver);
    },
    has: function (target, key) {
      var i = indexOf(key);

      return (i >= 0) ? true : R.has(target, key);
    }
  }));
})
