/* ---- SpeechSynthesisEvent ------------------------------------------ *
 * Web Speech's event interface. No binding declares it, so the name was
 * absent -- and the name is one of the handful a bot check reads off
 * window to decide which engine it is talking to: YouTube's integrity
 * code asks for it by name (2026-09-20), and every Firefox we claim to
 * be answers with a constructor.
 *
 * This provides the interface, not the feature: nothing here speaks, and
 * nothing ever dispatches one of these. Built like
 * SecurityPolicyViolationEvent -- a real Event subclass whose members
 * are accessors on the prototype, so a constructed one has no own
 * properties, exactly as a native event does. The utterance member is
 * required, as in Gecko: an event that names no utterance is not a
 * speech event, and a script that builds one to probe the interface
 * passes whatever it has.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, nsInterfaceProto = nsk.nsInterfaceProto,
      nsProtoGetter = nsk.nsProtoGetter, nsSlot = nsk.nsSlot;

  var SLOT = '\x01\x01NSK_speechEvent';
  var proto, SpeechSynthesisEvent;

  if (typeof global.SpeechSynthesisEvent === 'function' ||
      typeof global.Event !== 'function' || !global.Event.prototype) {
    return;
  }
  proto = Object.create(global.Event.prototype);

  SpeechSynthesisEvent = function (type, init) {
    var doc = global.document;
    var i, ev;

    if (!(this instanceof SpeechSynthesisEvent)) {
      throw new TypeError(
          "Constructor SpeechSynthesisEvent requires 'new'");
    }
    if (arguments.length < 2) {
      throw new TypeError('SpeechSynthesisEvent constructor: At least 2 ' +
                          'arguments required, but only ' +
                          arguments.length + ' passed');
    }
    i = (init === undefined || init === null) ? {} : init;
    if (i.utterance === undefined || i.utterance === null) {
      throw new TypeError("SpeechSynthesisEvent constructor: Missing " +
                          "required 'utterance' member of " +
                          'SpeechSynthesisEventInit.');
    }
    if (!doc || typeof doc.createEvent !== 'function') {
      throw new TypeError('no document to build an event from');
    }
    ev = doc.createEvent('Event');
    ev.initEvent(String(type), !!i.bubbles, !!i.cancelable, !!i.composed);
    /* this's prototype, not proto: a subclass brings its own. */
    Object.setPrototypeOf(ev, Object.getPrototypeOf(this));

    Object.defineProperty(ev, SLOT, {
      value: {
        utterance: i.utterance,
        charIndex: i.charIndex === undefined ? 0 : (i.charIndex >>> 0),
        charLength: i.charLength === undefined ? 0 : (i.charLength >>> 0),
        elapsedTime: i.elapsedTime === undefined ?
            0 : Number(i.elapsedTime),
        name: i.name === undefined ? '' : String(i.name)
      }
    });
    return ev;
  };

  SpeechSynthesisEvent.prototype = proto;
  nsInterfaceProto(SpeechSynthesisEvent, proto, 'SpeechSynthesisEvent');
  try {
    Object.defineProperty(SpeechSynthesisEvent, 'length',
                          { value: 2, configurable: true });
  } catch (e) { }

  ['utterance', 'charIndex', 'charLength', 'elapsedTime',
   'name'].forEach(function (n) {
    nsProtoGetter(proto, n, function () {
      return nsSlot(this, SLOT, 'get ' + n, 'SpeechSynthesisEvent')[n];
    });
  });

  def('SpeechSynthesisEvent', SpeechSynthesisEvent);
})
