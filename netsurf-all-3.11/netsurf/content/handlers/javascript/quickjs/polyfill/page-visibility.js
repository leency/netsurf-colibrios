/* ---- Page Visibility ----------------------------------------------- *
 * A tab that is not the one on screen IS hidden, and this used to answer
 * 'visible' unconditionally -- written before the browser had tabs. So a
 * backgrounded page went on polling, animating and reporting exactly as
 * if the user were looking at it, and every one of those timers came out
 * of the foreground tab's share of the scheduler.
 *
 * The steady-state answer comes from the front end through
 * __nsPageHidden(), so a tab created in the background (middle-clicked
 * link) reads correctly on its very first access, with no transition to
 * have missed. Transitions arrive as the private __nshidden /
 * __nsvisible window events fired by html_set_page_visibility(); this
 * turns them into the spec's `visibilitychange` at the document.
 *
 * The ColibriOS window being covered or minimised is still invisible to
 * us -- that is an OS-level fact nothing here can observe. */
(function (global, nsk) {
  "use strict";
  var markNative = nsk.markNative, nsHostProto = nsk.nsHostProto;

  var d = global.document;
  var probe = typeof global.__nsPageHidden === 'function' ?
      global.__nsPageHidden : null;

  if (!d) {
    return;
  }

  /* Last state seen, so the event only fires on an actual change and so
   * there is still an answer if the native probe is missing. */
  var hidden = false;
  try {
    hidden = probe ? !!probe() : false;
  } catch (e) { }

  function isHidden() {
    if (probe) {
      try {
        hidden = !!probe();
      } catch (e) { }
    }
    return hidden;
  }

  /* The accessors live on Document.prototype, as in every browser: own
   * properties on the document show in Object.getOwnPropertyNames(document)
   * (["location"] in Firefox), which BotGuard reads. The prototype can be
   * shared by the documents of one heap, so the getter asks the window of
   * the document it is read on rather than this realm's probe; this
   * realm's cached state is only the fallback for its own document. */
  function hiddenOf(doc) {
    var w = null;
    try {
      w = doc && doc.defaultView;
    } catch (e0) { }
    if (w && typeof w.__nsPageHidden === 'function') {
      try {
        return !!w.__nsPageHidden();
      } catch (e1) { }
    }
    return doc === d ? isHidden() : false;
  }
  var visGet = markNative(function () {
    return hiddenOf(this) ? 'hidden' : 'visible';
  });
  var hidGet = markNative(function () { return hiddenOf(this); });
  var visTarget = d;
  try {
    Object.defineProperty(visGet, 'name', { value: 'get visibilityState' });
    Object.defineProperty(hidGet, 'name', { value: 'get hidden' });
    visTarget = nsHostProto(d);
  } catch (e2) { }

  try {
    Object.defineProperty(visTarget, 'visibilityState',
                          { get: visGet, configurable: true,
                            enumerable: true });
    Object.defineProperty(visTarget, 'hidden',
                          { get: hidGet, configurable: true,
                            enumerable: true });
  } catch (e) {
    /* No accessors: fall back to plain properties kept up to date by the
     * transition events below. */
    d.visibilityState = hidden ? 'hidden' : 'visible';
    d.hidden = hidden;
  }

  function onChange(nowHidden) {
    if (hidden === nowHidden) {
      return;
    }
    hidden = nowHidden;

    /* Only meaningful if the accessors above failed; harmless otherwise
     * (defineProperty won, so these assignments are no-ops on a getter
     * with no setter -- in a try, because that throws in strict mode). */
    try {
      d.visibilityState = hidden ? 'hidden' : 'visible';
      d.hidden = hidden;
    } catch (e) { }

    try {
      var ev = d.createEvent ? d.createEvent('Event') : null;
      if (ev) {
        /* visibilitychange bubbles and is not cancelable. Pages listen
         * for it on the document, and jQuery-style code on the window
         * relies on the bubble to reach it. */
        ev.initEvent('visibilitychange', true, false);
        d.dispatchEvent(ev);
      }
    } catch (e) { }
  }

  global.addEventListener('__nshidden', function () { onChange(true); });
  global.addEventListener('__nsvisible', function () { onChange(false); });
})
