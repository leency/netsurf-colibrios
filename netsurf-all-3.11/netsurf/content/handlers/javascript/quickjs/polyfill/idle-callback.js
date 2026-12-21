/* ---- requestIdleCallback ------------------------------------------- *
 * Scripts defer non-urgent work to it and, when it is missing, either
 * do that work synchronously during load or skip it. There is no idle
 * period to measure without a scheduler, so the callbacks are run from a
 * timer and handed a deadline with a fixed budget -- the same shape a
 * caller gets from a real implementation on a busy frame.
 *
 * One queue and one timer, not a timer per callback. A work-slicing
 * scheduler asks for the next slice from inside the slice it is running,
 * and with a timer each, every slice waited out a whole turn of the main
 * loop. youtube.com's BotGuard (2026-09-14) is exactly that: a thousand
 * slices of ~22ms each, while a video played and a turn took 0.5-1.2s --
 * 22s of work spread over 207s, and the PO token it produces came after
 * the player had given up. So the timer drains the queue, callbacks
 * queued meanwhile included, until the budget is spent. The budget grows
 * with how long the turn made the queue wait (a quarter of that wait,
 * 50-250ms): a loop that is fast anyway keeps the plain 50ms, one that
 * crawls lets deferred work keep up with it.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, nsClearTimeout = nsk.nsClearTimeout,
      nsSetTimeout = nsk.nsSetTimeout;

  if (typeof global.requestIdleCallback !== 'function') {
    var ricQueue = [];
    var ricNext = 1;
    var ricTimer = null;
    var ricDue = 0;
    var ricArmedAt = 0;

    var ricDrain = function () {
      var start = +new Date();
      var waited = ricArmedAt > 0 ? start - ricArmedAt : 0;
      var budget = Math.min(250, Math.max(50, waited >> 2));
      var deadline = start + budget;
      var entry;

      ricTimer = null;
      ricDue = 0;
      ricArmedAt = 0;
      while (ricQueue.length > 0) {
        entry = ricQueue.shift();
        try {
          entry.cb({
            /* Always false: the timer IS this shim's idle period, so a
             * callback never runs "because the timeout expired". The old
             * formula answered true whenever timeout <= 50, i.e. on the
             * first fire -- and didTimeout:true is read by every
             * work-slicing scheduler as "the budget is void, drain the
             * whole queue now", turning cooperative chunks into one long
             * stall. (youtube passes timeout:3000.) */
            didTimeout: false,
            timeRemaining: function () {
              /* The spec caps a deadline at 50ms. */
              return Math.max(0, Math.min(50, deadline - +new Date()));
            }
          });
        } catch (e) {
          /* One callback's exception must not strand the rest of the
           * queue; rethrown from its own task, it is still reported as
           * uncaught. */
          nsSetTimeout(function () { throw e; }, 0);
        }
        if (+new Date() >= deadline) {
          break;
        }
      }
      if (ricQueue.length > 0) {
        ricArm(0);
      }
    };

    var ricArm = function (delay) {
      var due = +new Date() + delay;

      if (ricTimer !== null) {
        if (due >= ricDue) {
          return;
        }
        nsClearTimeout(ricTimer);
      }
      ricDue = due;
      if (ricArmedAt === 0) {
        ricArmedAt = +new Date();
      }
      ricTimer = nsSetTimeout(ricDrain, delay);
    };

    def('requestIdleCallback', function (callback, options) {
      var handle = ricNext++;
      var timeout = options && options.timeout ? Number(options.timeout) : 0;

      ricQueue.push({ handle: handle, cb: callback });
      /* Long enough to land after the current burst of work, short
       * enough that deferred work still happens promptly. */
      ricArm(timeout > 0 ? Math.min(timeout, 50) : 50);
      return handle;
    });

    def('cancelIdleCallback', function (handle) {
      var i;

      for (i = 0; i < ricQueue.length; i++) {
        if (ricQueue[i].handle === handle) {
          ricQueue.splice(i, 1);
          break;
        }
      }
      if (ricQueue.length === 0 && ricTimer !== null) {
        nsClearTimeout(ricTimer);
        ricTimer = null;
        ricDue = 0;
        ricArmedAt = 0;
      }
    });
  }
})
