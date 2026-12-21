/* ---- Number.prototype.toLocaleString -------------------------------- *
 * The engine's own toLocaleString is Number.prototype.toString wearing a
 * different name: it takes the arguments and ignores every one of them.
 * So the whole ECMA-402 side of number formatting -- grouping separators,
 * a fixed number of decimals, currencies, and percent -- silently did
 * nothing, and the raw double came back instead.
 *
 * browserscore.dev renders its headline score with
 *
 *     value.toLocaleString("en-US", {style: "percent",
 *                                    maximumFractionDigits: 0})
 *
 * and got "0.44976547105098635" where every browser shows "45%". Nineteen
 * digits at the h1's font size laid the document out 2251px wide inside a
 * 1015px window, which is the horizontal scrollbar that came with it.
 *
 * Intl.NumberFormat is right there (above, or native) and already knows
 * all of this, so route the method through it. The no-argument call
 * changes too, and correctly: (1234.5678).toLocaleString() is
 * "1,234.568" in a browser, not "1234.5678".
 *
 * Formatters are cached because pages call this in loops -- a table of
 * prices formats every cell with the same options -- and constructing one
 * per call would parse the option bag every time. */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn;

  var NF = global.Intl && global.Intl.NumberFormat;
  var SEP = String.fromCharCode(1);
  var cache = Object.create(null);
  var cached = 0;

  if (typeof NF !== 'function' || typeof Number !== 'function') {
    return;
  }

  function formatter(locales, options) {
    var key = null;

    /* An unstringifiable option bag (a cycle, a throwing toJSON) is
     * rare enough not to be worth a second cache design; it just goes
     * uncached. */
    try {
      key = (locales === undefined ? '' : String(locales)) + SEP +
            (options === undefined ? '' : JSON.stringify(options));
    } catch (e) {
      key = null;
    }

    if (key !== null && cache[key] !== undefined) {
      return cache[key];
    }

    var f = new NF(locales, options);

    /* A page that formats with a fresh option object per row would
     * otherwise grow this without bound. */
    if (key !== null) {
      if (cached >= 64) {
        cache = Object.create(null);
        cached = 0;
      }
      cache[key] = f;
      cached++;
    }
    return f;
  }

  function toLocaleString(locales, options) {
    var n = Number(this);

    /* Never worse than the engine's answer: if the formatter throws on
     * an option this polyfill does not know, fall back rather than
     * turning a rendered number into a page-breaking exception. */
    try {
      return formatter(locales, options).format(n);
    } catch (e) {
      return Number.prototype.toString.call(n);
    }
  }

  defOn(Number.prototype, 'toLocaleString', toLocaleString);
})
