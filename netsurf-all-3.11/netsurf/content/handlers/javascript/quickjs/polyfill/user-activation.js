/* navigator.userActivation (Firefox 120+).
 *
 * Sticky and transient activation as HTML defines them: a trusted keydown
 * (other than Escape), mousedown, pointerdown or touchend activates the
 * document and its ancestors, and the transient half lapses after five
 * seconds -- Firefox's dom.user_activation.transient.timeout. The core
 * leaves isTrusted set on the events it dispatches for real input and
 * clears it on everything a script builds, so this is the line
 * html_kos_user_gesture draws, seen from the page side.
 *
 * The listeners are capture-phase on the document and are added before
 * any page script runs, so a page's own mousedown handler already reads
 * isActive === true -- which is what "click to play" and popup code check.
 * A constant false would refuse them after a real click; a constant true
 * is activation without any input, which bot checks look for.
 *
 * Nothing consumes activation here (window.open and fullscreen do in
 * Firefox): neither is gated on it in this port. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, nsIllegalInterface = nsk.nsIllegalInterface,
      nsNavAccessor = nsk.nsNavAccessor, nsProtoGetter = nsk.nsProtoGetter,
      nsSlot = nsk.nsSlot;

  var nav = global.navigator;
  var doc = global.document;
  var SLOT = '\x01\x01NSK_activation';
  var TRANSIENT_MS = 5000;
  var dateNow = Date.now;
  var UserActivation, ua, state;

  if (!nav || !doc || typeof doc.addEventListener !== 'function') {
    return;
  }

  UserActivation = nsIllegalInterface('UserActivation');
  nsProtoGetter(UserActivation.prototype, 'hasBeenActive', function () {
    return nsSlot(this, SLOT, 'get hasBeenActive',
                  'UserActivation').last >= 0;
  });
  nsProtoGetter(UserActivation.prototype, 'isActive', function () {
    var s = nsSlot(this, SLOT, 'get isActive', 'UserActivation');

    return s.last >= 0 && dateNow() - s.last < TRANSIENT_MS;
  });

  state = { last: -1 };
  ua = Object.create(UserActivation.prototype);
  try {
    Object.defineProperty(ua, SLOT, { value: state });
  } catch (e) { }
  nsNavAccessor(nav, 'userActivation', ua);
  def('UserActivation', UserActivation);

  function note(ev) {
    var t, w, other, s;

    if (!ev || ev.isTrusted !== true ||
        (ev.type === 'keydown' && ev.key === 'Escape')) {
      return;
    }
    t = dateNow();
    state.last = t;
    /* Ancestors are activated whatever their origin; an access that
     * throws simply ends the walk. */
    try {
      w = global;
      while (w && w.parent && w.parent !== w) {
        w = w.parent;
        other = w.navigator ?
            w.navigator['\x01\x01NSK_userActivation'] : null;
        s = other ? other[SLOT] : null;
        if (s) {
          s.last = t;
        }
      }
    } catch (e2) { }
  }

  ['keydown', 'mousedown', 'pointerdown', 'touchend'].forEach(function (t) {
    try {
      doc.addEventListener(t, note, true);
    } catch (e3) { }
  });
})
