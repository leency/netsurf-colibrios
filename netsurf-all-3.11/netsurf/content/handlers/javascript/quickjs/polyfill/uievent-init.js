/* ---- UIEvent.initUIEvent ------------------------------------------ *
 * The UIEvent interface is generated from the IDL with stub accessors
 * and no global constructor, so document.createEvent('UIEvents') hands
 * back an object whose initUIEvent() and detail are dead. initEvent()
 * itself is native on Event; this patches the returned event's
 * prototype the first time one is created. */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn;

  if (typeof Document !== 'function' || !Document.prototype ||
      typeof Document.prototype.createEvent !== 'function') {
    return;
  }

  var nativeCreateEvent = Document.prototype.createEvent;

  function initUIEvent(type, bubbles, cancelable, view, detail) {
    this.initEvent(type, bubbles, cancelable);
    /* The generated accessors answer undefined; shadow them with own
     * properties carrying the initialised values. */
    Object.defineProperty(this, 'detail', {
      value: detail === undefined ? 0 : detail,
      writable: false,
      configurable: true
    });
    Object.defineProperty(this, 'view', {
      value: view === undefined ? null : view,
      writable: false,
      configurable: true
    });
  }

  defOn(Document.prototype, 'createEvent', function (iface) {
    var ev = nativeCreateEvent.call(this, iface);

    if (ev && typeof ev.initUIEvent !== 'function') {
      var proto = Object.getPrototypeOf(ev);

      if (proto && proto !== Object.prototype) {
        defOn(proto, 'initUIEvent', initUIEvent);
      }
      if (typeof ev.initUIEvent !== 'function') {
        defOn(ev, 'initUIEvent', initUIEvent);
      }
    }
    return ev;
  });
})
