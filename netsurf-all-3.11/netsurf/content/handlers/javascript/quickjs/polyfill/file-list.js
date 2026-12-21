/* ---- FileList ------------------------------------------------------ *
 * `input.files` is an array-like, and a page is entitled to ask what it
 * is an instance of. This lives outside the Blob block above because it
 * must exist even in a context that already has a Blob: the shape a
 * script tests against is the constructor, not the bytes.
 *
 * html5test does exactly `element.files && element.files instanceof
 * FileList`, and a missing global there is a ReferenceError that kills
 * its whole run -- which is only reachable now that `files` returns an
 * object at all (it used to be undefined and short-circuit away).
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, nsTagAs = nsk.nsTagAs, reportError = nsk.reportError;

  if (typeof global.FileList !== 'function') {
    var FileListImpl = function FileList() {
      this.length = 0;
    };

    FileListImpl.prototype.item = function (i) {
      i = Number(i) | 0;
      return (i >= 0 && i < this.length) ? this[i] : null;
    };
    if (typeof global.Symbol === 'function' && global.Symbol.iterator) {
      FileListImpl.prototype[global.Symbol.iterator] = function () {
        var self = this;
        var i = 0;

        return {
          next: function () {
            return (i < self.length) ?
                     { value: self[i++], done: false } :
                     { value: undefined, done: true };
          }
        };
      };
    }

    def('FileList', FileListImpl);
    nsTagAs(FileListImpl, 'FileList');
  }

  /* A minimal EventTarget for the JS-side classes below (FileReader,
   * EventSource). They need both halves of the DOM event convention --
   * addEventListener('load', fn) AND reader.onload = fn -- because which one
   * a page uses is not predictable, and a class that honours only one of them
   * silently drops half the callbacks. defineOn() wires an on<type> property
   * whose setter replaces the previous handler, which is what assignment
   * means; listeners added the other way are unaffected. */
  var NSEventTarget = (function () {
    function NSEventTarget() {
      this._nsl = {};
    }

    NSEventTarget.prototype.addEventListener = function (type, fn) {
      if (typeof fn !== 'function') { return; }
      if (!this._nsl[type]) { this._nsl[type] = []; }
      this._nsl[type].push(fn);
    };

    NSEventTarget.prototype.removeEventListener = function (type, fn) {
      var a = this._nsl[type];
      var i;

      if (!a) { return; }
      for (i = 0; i < a.length; i++) {
        if (a[i] === fn) { a.splice(i, 1); return; }
      }
    };

    NSEventTarget.prototype.dispatchEvent = function (ev) {
      var a = this._nsl[ev.type];
      var handler = this['on' + ev.type];
      var i;

      if (ev.target === undefined || ev.target === null) {
        ev.target = this;
        ev.currentTarget = this;
      }
      if (typeof handler === 'function') {
        try { handler.call(this, ev); } catch (e) { reportError(e); }
      }
      if (a) {
        a = a.slice();
        for (i = 0; i < a.length; i++) {
          try { a[i].call(this, ev); } catch (e2) { reportError(e2); }
        }
      }
      return true;
    };

    /* A plain event object. The real Event constructor is available, but
     * these carry extra members (data, lastEventId, loaded/total) that the
     * native class has no slots for. */
    NSEventTarget.event = function (type, props) {
      var ev = { type: type, bubbles: false, cancelable: false,
                 defaultPrevented: false, target: null, currentTarget: null,
                 preventDefault: function () { this.defaultPrevented = true; },
                 stopPropagation: function () { } };
      var k;

      if (props) {
        for (k in props) {
          if (Object.prototype.hasOwnProperty.call(props, k)) {
            ev[k] = props[k];
          }
        }
      }
      return ev;
    };

    return NSEventTarget;
  }());

  return { NSEventTarget: NSEventTarget };
})
