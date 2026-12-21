/* ---- InputEvent ---------------------------------------------------- *
 * UI Events' InputEvent, which Firefox has, and which bot checks list by
 * name (BotGuard on youtube.com reads it off window). It is also what
 * rich-text editors key their input model on: Slate takes the beforeinput
 * path when InputEvent.prototype.getTargetRanges is a function, Lexical
 * when a constructed InputEvent has it. The contenteditable section near
 * the top of this file already fires cancelable beforeinput and input for
 * each edit it makes, so those editors get the events that path promises,
 * and the ones it fires are built with this constructor.
 *
 * getTargetRanges() answers [] for the events we fire: there is no
 * StaticRange here, and an empty list is what both editors already handle
 * (they fall back to their own selection), as they must for synthetic
 * events in any browser.
 *
 * Built like SecurityPolicyViolationEvent -- an event from createEvent,
 * re-prototyped. The init members live under a \x01-prefixed key and are
 * read by accessors on the prototype, so a constructed event lists no own
 * properties, as in Firefox. The base is a UIEvent where createEvent can
 * make one, so UIEvent's accessors run against their own type; on the
 * plain-Event fallback detail and view are shadowed, because a UIEvent
 * getter on another kind of event calls the wrong native method (see
 * generics.js). */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, nsInterfaceProto = nsk.nsInterfaceProto,
      nsProtoGetter = nsk.nsProtoGetter, nsProtoMethod = nsk.nsProtoMethod,
      nsShared = nsk.nsShared, nsSlot = nsk.nsSlot;

  var SLOT = '\x01\x01NSK_inputEvent';
  var base = (typeof global.UIEvent === 'function' &&
              global.UIEvent.prototype) ? global.UIEvent.prototype :
      ((typeof global.Event === 'function' && global.Event.prototype) ?
       global.Event.prototype : null);
  var proto, InputEvent;

  if (base === null || typeof global.InputEvent === 'function') {
    return;
  }
  proto = Object.create(base);

  InputEvent = function (type, init) {
    var doc = global.document;
    var i, ev = null, ranges = [];

    if (!(this instanceof InputEvent)) {
      throw new TypeError("Constructor InputEvent requires 'new'");
    }
    if (arguments.length < 1) {
      throw new TypeError('InputEvent constructor: At least 1 argument ' +
                          'required, but only 0 passed');
    }
    if (!doc || typeof doc.createEvent !== 'function') {
      throw new TypeError('no document to build an event from');
    }
    i = (init === undefined || init === null) ? {} : init;

    try {
      ev = doc.createEvent('UIEvent');
    } catch (e) { }
    if (!ev) {
      ev = doc.createEvent('Event');
      try {
        Object.defineProperty(ev, 'detail', {
          value: i.detail === undefined ? 0 : i.detail, configurable: true
        });
        Object.defineProperty(ev, 'view', {
          value: i.view === undefined ? null : i.view, configurable: true
        });
      } catch (e2) { }
    }
    ev.initEvent(String(type), !!i.bubbles, !!i.cancelable, !!i.composed);
    /* this's prototype, not proto: `class X extends InputEvent` has its
     * own. */
    Object.setPrototypeOf(ev, Object.getPrototypeOf(this));

    if (i.targetRanges !== undefined && i.targetRanges !== null) {
      ranges = Array.prototype.slice.call(i.targetRanges);
    }
    Object.defineProperty(ev, SLOT, {
      value: {
        data: (i.data === undefined || i.data === null) ?
            null : String(i.data),
        inputType: i.inputType === undefined ? '' : String(i.inputType),
        isComposing: !!i.isComposing,
        dataTransfer: i.dataTransfer === undefined ? null : i.dataTransfer,
        targetRanges: ranges
      }
    });
    return ev;
  };

  InputEvent.prototype = proto;
  nsInterfaceProto(InputEvent, proto, 'InputEvent');
  try {
    Object.defineProperty(InputEvent, 'length',
                          { value: 1, configurable: true });
  } catch (e) { }

  ['data', 'dataTransfer', 'inputType', 'isComposing'].forEach(function (n) {
    nsProtoGetter(proto, n, function () {
      return nsSlot(this, SLOT, 'get ' + n, 'InputEvent')[n];
    });
  });
  nsProtoMethod(proto, 'getTargetRanges', function () {
    return nsSlot(this, SLOT, 'getTargetRanges',
                  'InputEvent').targetRanges.slice();
  }, 0);

  def('InputEvent', InputEvent);
  nsShared.InputEvent = InputEvent;
})
