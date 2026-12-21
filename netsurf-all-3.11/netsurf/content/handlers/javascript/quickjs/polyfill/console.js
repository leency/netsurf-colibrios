/* ---- console is a NAMESPACE, not an interface instance ------------- *
 * Its members are own properties of the `console` object itself, not
 * inherited from a prototype -- WebIDL says `namespace console`, and every
 * browser puts them there. The binding generator only knows how to build
 * interfaces, so ours arrived on Console.prototype and `console` itself
 * was an empty object.
 *
 * That difference is invisible until a page COPIES the console, and pages
 * do: capitalone.com wraps console.error to report through New Relic with
 *
 *	var consoleCpy = Object.assign({}, oldCons);
 *	consoleCpy.error = function (_) { ... };
 *	window.console = consoleCpy;
 *
 * Object.assign copies own enumerable properties, so here it copied
 * NOTHING and installed a console carrying one method. Angular's global
 * error handler ends with `console.warn(e)`, which threw "Object.warn is
 * not a function" -- inside the handler for the error it was reporting, so
 * the original error was lost too and the page kept the boot overlay.
 *
 * Hoisted as bound functions: a copy is called with the copy as `this`,
 * and the binding needs the real console to find its private data (without
 * the bind it would find none and silently drop the message). */
(function (global, nsk) {
  "use strict";

  var c = global.console, proto, seen = {};

  if (typeof c !== 'object' || c === null) {
    return;
  }

  for (proto = Object.getPrototypeOf(c);
       proto !== null && proto !== Object.prototype;
       proto = Object.getPrototypeOf(proto)) {
    Object.getOwnPropertyNames(proto).forEach(function (k) {
      var d;

      if (k === 'constructor' || seen[k] === true ||
          Object.prototype.hasOwnProperty.call(c, k)) {
        return;
      }
      d = Object.getOwnPropertyDescriptor(proto, k);
      if (d === undefined || typeof d.value !== 'function') {
        return;
      }
      seen[k] = true;
      Object.defineProperty(c, k, {
        value: d.value.bind(c),
        writable: true,
        enumerable: true,
        configurable: true
      });
    });
  }
})
