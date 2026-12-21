/* ---- Web Storage ------------------------------------------------ *
 * In-memory only: nothing is persisted across a page load.  Scripts
 * that merely read back what they wrote work; those expecting real
 * persistence degrade to "first visit" behaviour, which is the same
 * thing a private window does. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  var makeStorage = function () {
    var data = {};

    return {
      getItem: function (k) {
        k = String(k);
        return Object.prototype.hasOwnProperty.call(data, k) ? data[k] : null;
      },
      setItem: function (k, v) { data[String(k)] = String(v); },
      removeItem: function (k) { delete data[String(k)]; },
      clear: function () { data = {}; },
      key: function (i) {
        var keys = Object.keys(data);
        return (i >= 0 && i < keys.length) ? keys[i] : null;
      },
      get length() { return Object.keys(data).length; }
    };
  };

  if (!global.localStorage) { def('localStorage', makeStorage()); }
  if (!global.sessionStorage) { def('sessionStorage', makeStorage()); }
})
