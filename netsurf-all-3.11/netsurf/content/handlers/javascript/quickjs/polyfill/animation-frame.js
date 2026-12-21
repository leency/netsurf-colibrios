/* ---- animation frames ------------------------------------------- *
 * The generated Window binding EXPOSES requestAnimationFrame, but as a
 * do-nothing stub (returns undefined, never runs the callback), so a
 * mere existence check keeps the broken one. Probe it: a real
 * implementation returns a numeric handle. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, nsClearTimeout = nsk.nsClearTimeout,
      nsSetTimeout = nsk.nsSetTimeout;

  var rafBroken = true;
  try {
    rafBroken = (typeof global.requestAnimationFrame !== 'function') ||
                (global.requestAnimationFrame(function () { }) === undefined);
  } catch (e) { }
  if (rafBroken) {
    /* Frames paced by what a frame actually COSTS, not by a fixed 60 Hz.
     *
     * A fixed 16 ms cadence is a lie on this machine: youtube's frame
     * callback measures 1.8-5 s here, so the next frame is always already
     * overdue and the loop runs back to back for as long as the page keeps
     * asking -- 101 s of one search-results reload, during which the
     * fetcher was polled 89 times in 26 s and a 100 KB body took 42 s to
     * read (F12, 2026-08-15).
     *
     * The gate has to be checked when the timer FIRES, not when the frame
     * is requested: the universal shape is
     *     function frame(){ work(); requestAnimationFrame(frame); }
     * so the request happens INSIDE the callback, before that callback's
     * cost is known. Deciding the delay up front therefore always used the
     * previous frame's answer and let the backlog through.
     *
     * A cheap animation is unaffected (a 5 ms frame still gets ~60 Hz once
     * the floor is applied); an expensive one drops to the rate it was
     * really achieving anyway and hands the other half of the machine back
     * to layout, paint and the network -- which is what a real browser does
     * by firing rAF only when it is ready to paint. */
    var rafNext = 0;
    var rafRecs = {};
    var RAF_MIN = 16;
    var RAF_MAX = 1000;

    /* The pacing clock must be MONOTONIC. Date.now() is the elastic JS
     * clock, which can step BACK by minutes after a long run of script
     * (it did by 190 s after Monaco's in-thread TypeScript service had
     * chewed, 2026-09-05); rafNext computed before the step then sat in
     * the future for those minutes and every frame re-armed without
     * running -- IntelliSense's popup, which Monaco lays out on the next
     * frame, stayed visibility:hidden until something else repainted.
     * performance.now() is ratcheted (js__now_ms), so it never goes
     * back; and a due time further ahead than any frame could cost is a
     * clock anomaly, not a schedule, and is dropped. */
    var rafClock = function () {
      var p = global.performance;
      return (p && typeof p.now === 'function') ? p.now() : Date.now();
    };

    def('requestAnimationFrame', function (cb) {
      var id = 0;
      var rec = { cancelled: false, h: 0 };

      var tick = function () {
        var now = rafClock();
        var t0, cost;

        if (rec.cancelled) {
          delete rafRecs[id];
          return;
        }
        if (rafNext - now > RAF_MAX) {
          rafNext = now;
        }
        if (rafNext > now) {
          /* Not due yet: re-arm rather than run early. */
          rec.h = nsSetTimeout(tick, Math.ceil(rafNext - now));
          return;
        }
        /* Cancelling from inside the callback is a no-op, per spec. */
        delete rafRecs[id];
        t0 = now;
        try {
          cb(t0);
        } finally {
          cost = rafClock() - t0;
          /* A frame cheaper than the 16 ms budget keeps 60 Hz -- the wait
           * is the REST of its budget. One that overruns pays its own cost
           * as the gap, which is the 50% duty the rest of this port bounds
           * expensive work with (see KOS_FLUSH_BURST_BUDGET_MS). */
          if (cost <= RAF_MIN) {
            cost = RAF_MIN - cost;
          } else if (cost > RAF_MAX) {
            cost = RAF_MAX;
          }
          rafNext = rafClock() + cost;
        }
      };

      id = nsSetTimeout(tick, 0);
      rec.h = id;
      rafRecs[id] = rec;
      return id;
    });

    def('cancelAnimationFrame', function (handle) {
      var rec = rafRecs[handle];

      if (rec !== undefined) {
        rec.cancelled = true;
        nsClearTimeout(rec.h);
        delete rafRecs[handle];
      } else {
        nsClearTimeout(handle);
      }
    });
  }
})
