/* ---- New Relic: an agent that cannot arrive must not keep the meter
 * running ---------------------------------------------------------- *
 *
 * The browser agent ships as a small loader on the page's own domain plus
 * the real agent from js-agent.newrelic.com, which the blocklist refuses.
 * The loader never learns that it is on its own: it wraps every event
 * handler, timer, rAF, XHR, fetch and promise before the download is
 * even attempted, and each wrapped call goes through its event bus --
 * `emit` resolves a context, walks the listener list and pushes a record
 * into a per-feature backlog meant for the agent to drain. Nothing ever
 * drains it. On olx.ua that bus was the hottest frame of a scroll: 74 of
 * 345 samples, a fifth of the script time spent moving the VIP carousel,
 * on telemetry with nowhere to go.
 *
 * When the download fails the loader only unhooks the feature that asked
 * (its removeOnAbort signal); the wrappers and the bus stay. The loader
 * does own a global off switch, though: NREUM.ee.abort() -- the same call
 * its own "agent aborted" path makes when an instrument class fails to
 * construct. After it, every emit returns at its first test and the
 * backlog is dropped. The page-facing API survives it: window.newrelic
 * IS window.NREUM (the loader aliases them), and noticeError() and
 * friends are emits that now quietly do nothing -- which is exactly what
 * they did before, minus the work.
 *
 * Keyed on the DOM signal, not on the blocklist: the loader inserts a
 * <script src="https://js-agent.newrelic.com/..."> for the download and
 * that element gets an `error` event whether the request was refused
 * here or simply could not be made. With the blocklist off the script
 * loads, no error fires, and this never runs. */
(function (global, nsk) {
  "use strict";
  var nsSetTimeout = nsk.nsSetTimeout;

  (function () {
    var nrDone = false;

    function nrAgentFailed(ev) {
      var t = ev && ev.target;
      var src, nr;

      if (nrDone || !t || t.nodeName !== 'SCRIPT') {
        return;
      }
      src = String(t.src || '');
      if (src.indexOf('://js-agent.newrelic.com/') < 0) {
        return;
      }
      nr = global.NREUM;
      if (!nr || !nr.ee || typeof nr.ee.abort !== 'function' ||
          nr.ee.aborted) {
        return;
      }
      nrDone = true;

      /* After the loader's own handlers for this error have run, so its
       * per-feature cleanup sees the state it expects. */
      nsSetTimeout(function () {
        try {
          nr.ee.abort();
          if (global.console && global.console.log) {
            global.console.log('NRABORT agent script failed: ' + src);
          }
        } catch (e) { }
      }, 0);
    }

    /* A script's error event does not bubble; capture at the document,
     * which is on the path of every inserted element. */
    try {
      if (global.document &&
          typeof global.document.addEventListener === 'function') {
        global.document.addEventListener('error', nrAgentFailed, true);
      }
    } catch (e) { }
  })();
})
