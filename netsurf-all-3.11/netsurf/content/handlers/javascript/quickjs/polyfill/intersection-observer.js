/* IntersectionObserver reports every observed element as visible, once.
 * This is what makes lazy-loading sites work: their images and sections
 * stay blank forever otherwise, because the callback that swaps
 * data-src into src only ever runs on intersection. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, needsCtor = nsk.needsCtor,
      nsRectOf = nsk.nsRectOf, nsRectsOf = nsk.nsRectsOf,
      nsSetTimeout = nsk.nsSetTimeout, warn = nsk.warn,
      withCallback = nsk.withCallback;

  if (needsCtor('IntersectionObserver', withCallback)) {
    var IO = function IntersectionObserver(cb, opts) {
      this._cb = cb;
      this.root = (opts && opts.root) || null;
      this.rootMargin = (opts && opts.rootMargin) || '0px 0px 0px 0px';
      this.thresholds = [0];
      /* el -> registry record, so observe()/unobserve() are lookups.
       * They were linear scans of the whole registry, and a framework
       * that re-observes its 300 cards on every render made observe()
       * the single hottest function of the airbnb load -- 64% of all
       * JS samples were inside its dup-check loop. Wrapper identity is
       * stable on this port (the old `===` scan relied on it too), so
       * an element can key a Map. (The Map fallback further down this
       * file is not defined yet where IO itself is -- but this body
       * runs when a page constructs an observer, long after either the
       * native Map or that fallback is in place.) */
      this._recs = new Map();
    };

    /* The Entry global is not decoration: the W3C IntersectionObserver
     * polyfill (bundled by paypal.com among others) decides whether to
     * install itself with
     *
     *   'IntersectionObserver' in window &&
     *   'IntersectionObserverEntry' in window &&
     *   'intersectionRatio' in window.IntersectionObserverEntry.prototype
     *
     * With only the constructor here, that check failed and the page's own
     * polyfill took over: a MutationObserver on the whole document plus a
     * 100ms-throttled sweep of getBoundingClientRect over every observed
     * element. On paypal.com that sweep never went quiet -- each callback
     * re-rendered the app, the re-render mutated the DOM, the mutation
     * scheduled the next sweep -- an endless remount at 100% CPU. Passing
     * the check keeps the page on OUR observer, which reports each element
     * visible once and stays silent after.
     *
     * The prototype carries the field defaults; a real entry's own
     * properties shadow them. That satisfies the `in`-prototype probe the
     * same way the native class does. */
    var IOEntry = function IntersectionObserverEntry(init) {
      var k;

      for (k in init) {
        if (Object.prototype.hasOwnProperty.call(init, k)) {
          this[k] = init[k];
        }
      }
    };

    IOEntry.prototype.time = 0;
    IOEntry.prototype.target = null;
    IOEntry.prototype.rootBounds = null;
    IOEntry.prototype.boundingClientRect = null;
    IOEntry.prototype.intersectionRect = null;
    IOEntry.prototype.intersectionRatio = 0;
    IOEntry.prototype.isIntersecting = false;

    /* Geometry for an entry. It must be real: callers reach straight into
     * it -- `entry.boundingClientRect.top` -- with no guard, because a
     * real IntersectionObserver always supplies it. A null here throws
     * inside the callback, and the throw is invisible: the caller has
     * already flipped its own "handled" flag, so its fallback timer
     * declines to fire and the promise it was going to resolve never
     * settles. techpowerup.com's bot check hung there, at the probe that
     * measures a fixed 50x50 div against the viewport. */
    var ioRect = nsRectOf;		/* see nsRectsOf(), above */

    var ioViewportRect = function () {
      var w = global.innerWidth || 0;
      var h = global.innerHeight || 0;

      return { x: 0, y: 0, top: 0, left: 0, bottom: h, right: w,
               width: w, height: h };
    };

    /* Real intersection, not "everything is visible".
     *
     * Reporting every element as visible once is enough for a lazy-loader --
     * it swaps data-src into src and is done -- but it is a lie, and a page
     * that CROSS-CHECKS it against its own measurement catches us out.
     * paypal.com's sticky QR badge combines exactly those two signals:
     *
     *   new IntersectionObserver(([e]) => {
     *     if (e.isIntersecting) setVisible(true);
     *     else setVisible(e.boundingClientRect.bottom < 0);
     *   })
     *   ...and separately, on scroll: setPast(el.getBoundingClientRect().bottom < 0)
     *
     * With the observer always saying "visible" and gBCR telling the truth,
     * its expanded/minimized state machine had two inputs that disagreed and
     * flipped between states for ever -- the 93px <-> 220px badge that has
     * been in every log of this page, and the remount loop behind it.
     *
     * Honest intersection is only possible now because the port grew a real
     * scroll event (html_fire_scroll_event); before that, an element below
     * the fold would have reported "not visible" and never been asked again,
     * which is precisely why the lie was there. Lazy content above the fold
     * still fires immediately; below the fold it fires when scrolled to,
     * which is what lazy loading means.
     */
    var ioEntries = [];		/* {observer, el, wasIntersecting, reported} */
    var ioDeadCount = 0;	/* entries unobserved since the last compact */
    var ioSweepSeq = 0;		/* grouping tag; see ioEvaluate */
    var ioScheduled = false;
    var ioPending = false;	/* some entry is still waiting for layout */
    /* ...and WHICH of the two waits it is. Only one of them may re-arm a
     * sweep off every single reflow.
     *
     * `ioPendingFresh` is an entry that has never had a box: the settle
     * ladder and the `__nsreflow` hook exist for it, and answering it late
     * means a lazy section that never reveals itself.
     *
     * `ioPending` alone is an entry that HAS measured and is momentarily
     * between boxes. On a page that re-boxes without end that is true
     * after every re-box, for ever -- meta.com, 2026-09-09: 365 full
     * re-boxes, and a sweep of 143 targets costing 15-41 ms armed off each
     * one, `IOSWEEP n=143 delivered=0` fifty-seven times in a row. The
     * entry does deserve another look, but on the sweep the mutation and
     * scroll paths already schedule, not on a private one per reflow. */
    var ioPendingFresh = false;
    var ioSettleAt = 0;		/* index into ioSettleDelays */
    var ioSettleArmed = false;
    /* Layout on this port can be seconds behind the mutation that caused it,
     * so the wait has to be long and cheap rather than short and frequent.
     * Gives up after ~15s, at which point 0x0 is taken at face value. */
    var ioSettleDelays = [80, 200, 500, 1000, 2000, 4000, 7000];
    /* The trace must not go through warn(): that calls global.console.warn,
     * and paypal.com replaces the whole console object with its self-XSS
     * banner wrapper, so the first attempt at this logged nothing at all.
     * The polyfill runs before any page script, so this reference is the
     * real binding and no later assignment can shadow it. */
    var ioTraceLog = (global.console && global.console.log) || null;
    /* ...and the object to call it ON. Capturing only the function was half
     * the job: a page that replaces `window.console` wholesale (paypal.com's
     * self-XSS banner does) leaves `ioTraceLog.call(global.console, ...)`
     * handing the real binding a receiver that is not a console, which
     * throws into the try/catch below and silences every trace from that
     * moment on -- exactly when a page has grown interesting enough to be
     * worth tracing. */
    var ioTraceCons = global.console;

    /* rootMargin, px only -- the one form pages actually write. Expands (or
     * with negative values shrinks) the root rect, per spec. */
    var ioMargins = function (spec) {
      var parts = String(spec || '0px').trim().split(/\s+/);
      var v = [];
      var i;

      for (i = 0; i < 4; i++) {
        var raw = parts[i % parts.length];
        var n = parseFloat(raw);

        v.push(isNaN(n) ? 0 : n);
      }
      /* top right bottom left, like CSS. */
      return { top: v[0], right: v[1], bottom: v[2], left: v[3] };
    };

    var ioIntersect = function (observer, el, pre, rootPre) {
      var r = (pre === undefined) ? ioRect(el) : pre;
      var root = (rootPre !== undefined ? rootPre :
                  (observer.root ? ioRect(observer.root) : null)) ||
                 ioViewportRect();

      if (r === null) {
        /* No box at all right now (unlaid, mid re-box, display:none):
         * report it as empty AND flag the reason, so ioEvaluate can hold
         * the last answer instead of flapping isIntersecting. */
        return { rect: { x: 0, y: 0, top: 0, left: 0, bottom: 0, right: 0,
                         width: 0, height: 0 },
                 rootBounds: root,
                 intersectionRect: { x: 0, y: 0, top: 0, left: 0,
                                     bottom: 0, right: 0,
                                     width: 0, height: 0 },
                 ratio: 0, isIntersecting: false, empty: true,
                 nobox: true };
      }
      var m = ioMargins(observer.rootMargin);
      var top = root.top - m.top;
      var left = root.left - m.left;
      var bottom = root.bottom + m.bottom;
      var right = root.right + m.right;
      var iw = Math.min(r.right, right) - Math.max(r.left, left);
      var ih = Math.min(r.bottom, bottom) - Math.max(r.top, top);
      var area = r.width * r.height;
      var inter;

      /* A zero-area target -- css-intersection-observer 2.4 says an
       * edge-adjacent one is intersecting, with ratio 1: the test is
       * inclusive, not "positive overlap". youtube's channel avatar is
       * exactly this before it loads, a 24x0 <yt-img-shadow> whose own
       * visibility monitor (rootMargin -0.1px) is what sets the src, so
       * `iw <= 0 || ih <= 0` reported it out of view for ever and only
       * the first row's avatar, which some other path had loaded, ever
       * appeared. */
      if (area <= 0) {
        var touches = iw >= 0 && ih >= 0;

        inter = { x: 0, y: 0, top: 0, left: 0, bottom: 0, right: 0,
                  width: 0, height: 0 };
        return { rect: r, rootBounds: root, intersectionRect: inter,
                 ratio: touches ? 1 : 0, isIntersecting: touches,
                 empty: true };
      }

      if (iw <= 0 || ih <= 0) {
        inter = { x: 0, y: 0, top: 0, left: 0, bottom: 0, right: 0,
                  width: 0, height: 0 };
        return { rect: r, rootBounds: root, intersectionRect: inter,
                 ratio: 0, isIntersecting: false, empty: false };
      }

      inter = {
        x: Math.max(r.left, left), y: Math.max(r.top, top),
        left: Math.max(r.left, left), top: Math.max(r.top, top),
        right: Math.min(r.right, right), bottom: Math.min(r.bottom, bottom),
        width: iw, height: ih
      };

      return {
        rect: r, rootBounds: root, intersectionRect: inter,
        ratio: area > 0 ? (iw * ih) / area : 0,
        /* A zero-area element inside the root still intersects, per spec. */
        isIntersecting: true,
        empty: area <= 0
      };
    };

    /* Re-evaluate everything and deliver what changed. Entries are grouped
     * per observer, because the callback signature is (entries, observer). */
    var ioEvaluate = function (force) {
      var byObserver = [];

      ioSweepSeq++;
      var i, j;
      var els = [];
      var roots = [];		/* distinct non-null roots, measured once */
      var rootRects = [];
      var ioHeldBack = false;	/* some crossing was capped out of this sweep */

      /* Both waits are answers about THIS sweep, so recompute them from
       * scratch. They used to be write-only here and cleared in one place
       * -- the settle ladder -- so a single entry that was once between
       * boxes left `ioPending` true for the rest of the document's life,
       * and the `__nsreflow` hook then bought a full sweep after every
       * reflow the page ever did. */
      ioPending = false;
      ioPendingFresh = false;

      /* Sweep out anything unobserved since last time, in one pass. */
      if (ioDeadCount > 0) {
        var live = [];

        for (i = 0; i < ioEntries.length; i++) {
          if (ioEntries[i].dead !== true) {
            live.push(ioEntries[i]);
          }
        }
        ioEntries = live;
        ioDeadCount = 0;
      }

      for (i = 0; i < ioEntries.length; i++) {
        var e = ioEntries[i];

        els.push(e.el);
        if (e.observer.root && roots.indexOf(e.observer.root) === -1) {
          roots.push(e.observer.root);
        }
      }

      /* One measuring call for the whole registry, before anything is
       * decided: the answers are a snapshot of the same layout either way,
       * and per-element measuring was the entire cost of this function.
       * A root was measured once per ENTRY before, which on an observer
       * with a scroll container and many targets doubled the bill. */
      var rects = nsRectsOf(els);

      if (roots.length) {
        rootRects = nsRectsOf(roots);
      }

      for (i = 0; i < ioEntries.length; i++) {
        var rec = ioEntries[i];
        var rootPre = rec.observer.root ?
            rootRects[roots.indexOf(rec.observer.root)] : null;
        var s = ioIntersect(rec.observer, rec.el, rects[i], rootPre);

        /* An element that measures 0x0 has not been laid out yet -- which is
         * NOT the same as "not visible", and reporting it as such is a lie
         * in the other direction from the one this replaced. It is the
         * common case here: React mounts a section, observes it, and the
         * re-box that gives it a box lands SECONDS later, so paypal.com's
         * whole page answered isect=0 bottom=0 and no lazy section could
         * ever reveal itself. Hold such an entry back until it measures
         * something, or until the retries below give up -- after that
         * 0x0 really does mean not rendered (display:none), and false is
         * the right answer. */
        /* "Not laid out yet" is NO BOX (empty getClientRects), which is
         * what ioRect() flags as nobox. A box that exists but has zero
         * area is a laid-out element -- youtube's 24x0 avatar shell --
         * and holding it back on `empty` kept it pending until the settle
         * loop gave up, ~15 s after everything around it had rendered. */
        if (s.nobox === true && rec.everMeasured !== true &&
            rec.gaveUp !== true) {
          rec.pending = true;
          ioPending = true;
          ioPendingFresh = true;
          continue;
        }

        /* The other half of the hold-back above: an element that HAS
         * measured before and now has NO BOX AT ALL is between boxes (a
         * re-box tore its box down; the rebuild lands next reflow).
         * Reporting that as isIntersecting=false made React unmount the
         * lazy section, remount it after the reflow, and mutate the DOM
         * into the next re-box -- the same feedback loop as the
         * ResizeObserver one. The flag rides on the ioRect() measurement
         * itself (empty getClientRects), so this costs no second engine
         * round-trip; a genuinely zero-sized but laid-out element still
         * reports normally. */
        if (s.nobox === true && rec.everMeasured === true) {
          /* Between boxes: hold the last answer -- but say so, or nothing
           * ever looks again. `ioPending` is what the `__nsreflow` hook and
           * the settle ladder below test, and skipping the entry silently
           * left its visibility frozen at whatever it last was. A feed that
           * re-boxes on a timer (tomshardware.com's video carousel does)
           * can swallow the one sweep a scroll schedules that way, and then
           * the page believes nothing is on screen for the rest of its
           * life. */
          ioPending = true;
          continue;
        }

        if (s.nobox !== true) {
          rec.everMeasured = true;
        }
        rec.pending = false;

        if (rec.reported && s.isIntersecting === rec.wasIntersecting &&
            force !== true) {
          continue;
        }
        var priorReported = rec.reported;
        var priorWas = rec.wasIntersecting;

        /* Group by observer via a per-sweep tag on the observer itself.
         * This used to be a linear scan of byObserver per record, which
         * with an observer PER CARD (the olx.ua pattern that motivated
         * the delivery budget below) made the grouping pass O(cards^2) --
         * the same shape the observe() dup-check had before _recs. */
        var grp;

        if (rec.observer._grpSeq === ioSweepSeq) {
          grp = byObserver[rec.observer._grpIdx];
        } else {
          grp = { observer: rec.observer, entries: [], recs: [],
                  prior: [] };
          rec.observer._grpSeq = ioSweepSeq;
          rec.observer._grpIdx = byObserver.length;
          byObserver.push(grp);
        }

        /* One callback per observer per sweep is still ONE React commit
         * sized by however many targets crossed together -- and a scroll
         * jump on airbnb crossed 88 at once, an 88-section synchronous
         * mount that held the machine for 38.7 s (header frozen, input
         * dead), after which the cost-scaled re-box debounce charged the
         * NEXT re-box 14 s of delay. Cap what one sweep hands one
         * observer; a held-back record is left UNFLIPPED, so the
         * follow-up sweep (scheduled below) re-detects the same crossing
         * and continues where this one stopped. The spec batches
         * everything, but the spec assumes commits cost milliseconds. */
        if (grp.entries.length >= IO_GROUP_MAX) {
          ioHeldBack = true;
          continue;
        }

        rec.reported = true;
        rec.wasIntersecting = s.isIntersecting;

        var entry = new IOEntry({
          target: rec.el,
          isIntersecting: s.isIntersecting,
          intersectionRatio: s.ratio,
          time: Date.now(),
          boundingClientRect: s.rect,
          intersectionRect: s.intersectionRect,
          rootBounds: s.rootBounds
        });

        grp.entries.push(entry);
        grp.recs.push(rec);
        grp.prior.push([priorReported, priorWas]);
      }



      /* Deliver on a time budget instead of all at once. Every group here
       * is one page callback, and olx.ua keeps an IntersectionObserver PER
       * CARD, so a sweep over a row of the VIP carousel was eight React
       * commits back to back -- 1-2 s with input frozen. A real browser
       * runs the same commits in a few ms each, which is why the spec's
       * deliver-everything batching is affordable there and not here.
       *
       * What is not delivered is not dropped: its entries' pre-report
       * state is restored, so the next sweep re-detects the same crossings
       * and continues where this one stopped. The first group always goes
       * out whatever the clock says, so no observer can be starved, and
       * where callbacks are cheap the budget never runs out and this reads
       * exactly like the old loop. */
      var ioDeadline = Date.now() + IO_BUDGET;

      for (i = 0; i < byObserver.length; i++) {
        if (i > 0 && Date.now() > ioDeadline) {
          for (; i < byObserver.length; i++) {
            for (j = 0; j < byObserver[i].recs.length; j++) {
              byObserver[i].recs[j].reported = byObserver[i].prior[j][0];
              byObserver[i].recs[j].wasIntersecting =
                  byObserver[i].prior[j][1];
            }
          }
          ioSchedule();
          break;
        }
        try {
          byObserver[i].observer._cb(byObserver[i].entries,
                                     byObserver[i].observer);
        } catch (e) {
          /* Swallowing this is what hid an earlier bug for so long. */
          warn('IntersectionObserver callback threw: ' + describe(e));
        }
      }

      /* Crossings the per-group cap held back: their records are
       * unflipped, so the next sweep re-detects them -- make sure there
       * IS a next sweep even with no further scroll or mutation. */
      if (ioHeldBack) {
        ioSchedule();
      }
    };

    /* Keep asking while anything is still unmeasured. One timer for the
     * whole registry, not one per observe(), and it stops as soon as
     * everything has been measured once. */
    var ioSettle = function () {
      if (ioSettleArmed || ioSettleAt >= ioSettleDelays.length) {
        return;
      }
      ioSettleArmed = true;
      nsSetTimeout(function () {
        var i;

        ioSettleArmed = false;
        ioPending = false;
        ioEvaluate(false);
        if (ioPending) {
          ioSettleAt++;
          if (ioSettleAt >= ioSettleDelays.length) {
            /* Out of patience: let the next pass report them honestly. */
            for (i = 0; i < ioEntries.length; i++) {
              if (ioEntries[i].pending) {
                ioEntries[i].gaveUp = true;
              }
            }
            ioEvaluate(false);
          } else {
            ioSettle();
          }
        }
      }, ioSettleDelays[ioSettleAt]);
    };

    /* What the last sweep cost, and when it ended. A sweep is only as
     * expensive as the callbacks it fires, and those are page code: on
     * olx.ua's VIP carousel one sweep re-renders the cards that crossed the
     * edge and takes 700-1600 ms. */
    var ioLastCost = 0;
    var ioLastEnd = 0;
    var ioLastScroll = 0;	/* when the last scroll event arrived */
    var ioDeferSince = 0;	/* when the pending sweep first wanted to run */
    var ioSchedArmedAt = 0;	/* when the pending sweep's timer was armed */
    /* How long a sweep may spend delivering callbacks before it stops and
     * continues in the next one, and how quiet the scroll has to be before
     * a sweep runs at all. Both in ms, and both only ever bite where a
     * callback is expensive -- see ioRunSweep() and the delivery loop. */
    var IO_BUDGET = 250;
    var IO_QUIET = 200;
    var IO_MAX_DEFER = 1500;
    /* How long a scheduled sweep may stay pending before the next scroll or
     * mutation is allowed to arm another one. Comfortably above
     * IO_MAX_DEFER, so an honestly deferring sweep is never doubled up. */
    var IO_STUCK = 4000;
    /* Least time between two sweeps armed purely by the reflow safety net
     * (an entry between boxes, nothing new to measure). Long enough that a
     * re-box storm cannot pay for one sweep per re-box, short enough that a
     * carousel re-boxing on a timer is still answered promptly. */
    var IO_REFLOW_GAP = 500;
    /* Most entries one sweep may hand ONE observer -- one callback is one
     * framework commit, and its size is this. See the cap in ioEvaluate. */
    var IO_GROUP_MAX = 12;
    /* Slow sweeps get a log line each, at most this many per document. */
    var ioSweepBudget = 60;

    /* Hold the sweep while the user is still dragging.
     *
     * A sweep costs what its callbacks cost, and those are page code: on
     * olx.ua's VIP carousel one callback is one React commit of about
     * 250 ms here. Running those between wheel events is precisely what
     * makes scrolling stutter -- a fast browser gets away with it because
     * it finishes long before the next event arrives, not because the work
     * belongs there. So wait for a quiet moment and do it then, with a
     * ceiling so a continuous drag cannot mute the observer outright
     * (infinite-scroll pages need it to fire eventually). Where callbacks
     * are cheap this changes nothing measurable: the hold is at most one
     * IO_QUIET, and the page was never stuttering to begin with. */
    var ioRunSweep = function () {
      var now = Date.now();
      var sinceScroll = now - ioLastScroll;
      var sinceDefer = now - ioDeferSince;
      var t0;

      /* A backward clock must not mute the observer.
       *
       * Date.now() on this port is the wall clock minus the elastic debt
       * (date_now() in quickjs.c) and is NOT ratcheted the way
       * performance.now() is, so it can step back -- and a negative delta
       * satisfies BOTH tests at once: "scrolled less than IO_QUIET ago" and
       * "deferred for less than IO_MAX_DEFER". The sweep then re-armed
       * itself every 200 ms and never ran, with `ioScheduled` stuck true so
       * that no later scroll could arm a real one either. */
      if (sinceScroll >= 0 && sinceScroll < IO_QUIET &&
          sinceDefer >= 0 && sinceDefer < IO_MAX_DEFER) {
        ioSchedArmedAt = now;
        nsSetTimeout(ioRunSweep, IO_QUIET);
        return;
      }

      ioScheduled = false;
      ioDeferSince = 0;

      t0 = now;
      ioEvaluate(false);
      ioLastEnd = Date.now();
      ioLastCost = ioLastEnd - t0;
      if (ioLastCost >= 200 && ioSweepBudget > 0 && ioTraceLog !== null) {
        ioSweepBudget--;
        try {
          ioTraceLog.call(ioTraceCons,
                          'IOSWEEP ms=' + ioLastCost +
                          ' n=' + ioEntries.length);
        } catch (e) { }
      }
    };

    var ioSchedule = function () {
      var gap, since;
      var now = Date.now();

      if (ioScheduled) {
        /* ...unless the sweep we are waiting for is long overdue. Every
         * scroll, mutation and reflow comes through here, so one timer that
         * never arrives -- or one that keeps deferring itself -- mutes the
         * observer for the rest of the page's life, and nothing says so.
         * Re-arming is cheap and a duplicate sweep is harmless: ioEvaluate
         * only delivers what actually changed. */
        if (now - ioSchedArmedAt >= 0 && now - ioSchedArmedAt < IO_STUCK) {
          return;
        }
      }
      ioScheduled = true;
      ioSchedArmedAt = now;

      /* Leave a gap proportional to what the last sweep cost, so the page
       * gets painted between sweeps instead of after all of them.
       *
       * At zero delay this ran one sweep per scroll event, and with a sweep
       * costing about as long as the gap between events they queued back to
       * back: 6.9 s of the 7.3 s a 25-frame scroll window spent on olx.ua
       * was inside these callbacks, with no time left to paint. In a real
       * browser a sweep is sub-millisecond and per-event is free -- which
       * is why the delay is derived from the measured cost rather than
       * fixed: on every page where this was never a problem ioLastCost
       * stays near zero and the behaviour is exactly as before.
       *
       * Capped, so one pathological sweep cannot mute the observer, and
       * measured from the END of the last sweep, so time the user spent
       * reading counts towards the gap and a scroll after a pause is
       * answered at once. */
      gap = ioLastCost;
      if (gap > 500) {
        gap = 500;
      }
      since = now - ioLastEnd;
      /* Same backward-clock guard as ioRunSweep: a negative `since` would
       * otherwise LENGTHEN the wait rather than shorten it. */
      gap = (since >= 0 && since < gap) ? gap - since : 0;

      if (ioDeferSince === 0) {
        ioDeferSince = Date.now();
      }
      nsSetTimeout(ioRunSweep, gap);
    };

    IO.prototype.observe = function (el) {
      var rec;

      if (!el) {
        return;
      }
      /* The dup-check is the observe() hot path: frameworks re-observe
       * everything they render, every render. */
      if (this._recs.has(el)) {
        return;
      }
      rec = { observer: this, el: el, wasIntersecting: false,
              reported: false };
      this._recs.set(el, rec);
      ioEntries.push(rec);
      ioSchedule();

      /* A fresh element has no laid-out box yet; the settle loop waits for
       * one rather than reporting it invisible. Restart the backoff -- a
       * new observation deserves the full patience even if an earlier one
       * has already exhausted it. */
      ioSettleAt = 0;
      ioSettle();
    };

    /* Removal marks the record dead and lets the next sweep compact the
     * registry array in one pass: splice() per element made unobserve()
     * O(registry) too, and pages unobserve in bursts. Dead records keep
     * no element alive longer than the sweep gap. */
    IO.prototype.unobserve = function (el) {
      var rec = this._recs.get(el);

      if (rec === undefined) {
        return;
      }
      this._recs['delete'](el);
      rec.dead = true;
      ioDeadCount++;
    };

    IO.prototype.disconnect = function () {
      this._recs.forEach(function (rec) {
        rec.dead = true;
        ioDeadCount++;
      });
      this._recs.clear();
    };

    IO.prototype.takeRecords = function () { return []; };

    /* What makes honesty affordable: the engine's scroll event. Already at
     * most one in flight per document, so no throttle of our own. */
    try {
      global.addEventListener('scroll', function () {
        ioLastScroll = Date.now();
        ioSchedule();
      }, false);
      /* The same hook in the CAPTURE phase on the document, which is the
       * only way to hear a scroll that is not the window's. A page whose
       * content scrolls inside an `overflow-y: auto` container -- Apple TV
       * scrolls `.scrollable-page`, not the document -- fires `scroll` at
       * that element, and CSSOM-view says an element's scroll event does
       * not bubble, so the window listener above never hears it. Capture
       * still runs: the path from the document down to the target is
       * walked whatever `bubbles` says.
       *
       * Without it every lazily-loaded card below the first screen stayed
       * at isIntersecting=false for ever -- tv.apple.com's episode
       * thumbnails never rendered, however far the page was scrolled.
       */
      if (global.document && global.document.addEventListener) {
        global.document.addEventListener('scroll', function () {
          ioLastScroll = Date.now();
          ioSchedule();
          if (ioPending) { ioSettleAt = 0; ioSettle(); }
        }, true);
      }
      /* Scrolling is also the moment a lazy section finally gets a box. */
      global.addEventListener('scroll', function () {
        if (ioPending) { ioSettleAt = 0; ioSettle(); }
      }, false);
      global.addEventListener('resize', function () { ioSchedule(); }, false);
      /* Sweeps measure passively (never force a re-box), so a held-back
       * entry gets its box only when the scheduled re-box lands -- and the
       * engine announces that layout with `__nsreflow`. Without this hook
       * the held entries would wait for the settle ladder's next timer
       * instead of measuring as soon as real geometry exists. */
      global.addEventListener('__nsreflow', function () {
        /* An entry still waiting for its FIRST box is what this hook was
         * written for: the box exists now, measure it now. */
        if (ioPendingFresh) {
          ioSchedule();
          return;
        }
        /* An entry merely between boxes also deserves another look, but
         * not one per reflow: on a page whose script never stops
         * re-rendering that is a full sweep of every target after every
         * re-box, delivering nothing (see ioPendingFresh). Let the
         * mutation and scroll paths schedule normally, and back this
         * safety net off to one sweep per IO_REFLOW_GAP so a document that
         * re-boxes on a timer still cannot freeze its own visibility. */
        if (ioPending) {
          var since = Date.now() - ioLastEnd;

          if (since < 0 || since >= IO_REFLOW_GAP) {
            ioSchedule();
          }
        }
      }, false);
    } catch (e) {
      warn('IntersectionObserver: no scroll hook (' + describe(e) + ')');
    }
    /* A live look at the registry, for probe.js (F4).
     *
     * Every other diagnostic here is a budgeted log line, and every budget is
     * long spent by the time a page has been scrolled by hand -- which is
     * exactly the moment worth looking at, because a lazy section that stays
     * a spinner after it has been scrolled into view is either a target this
     * registry never re-measured or one the page was told about and ignored.
     * Returns plain data; prints nothing by itself. */
    try {
      global.__nsIODump = function (limit) {
        var out = [], i, n = ioEntries.length;

        if (typeof limit !== 'number' || limit <= 0) { limit = 40; }
        for (i = 0; i < n && out.length < limit; i++) {
          var rec = ioEntries[i];
          var s;

          try {
            s = ioIntersect(rec.observer, rec.el, undefined, undefined);
          } catch (e) { s = null; }
          out.push({
            tag: (rec.el && rec.el.nodeName) || '?',
            cls: ((rec.el && typeof rec.el.className === 'string') ?
                  rec.el.className : '-').slice(0, 34),
            top: s ? Math.round(s.rect.top) : null,
            bottom: s ? Math.round(s.rect.bottom) : null,
            h: s ? Math.round(s.rect.height) : null,
            nobox: s ? (s.nobox === true) : null,
            now: s ? (s.isIntersecting ? 1 : 0) : null,
            was: rec.wasIntersecting ? 1 : 0,
            reported: rec.reported ? 1 : 0,
            margin: rec.observer.rootMargin
          });
        }
        return { n: n, pending: ioPending ? 1 : 0,
                 fresh: ioPendingFresh ? 1 : 0,
                 scheduled: ioScheduled ? 1 : 0,
                 sinceScroll: Date.now() - ioLastScroll,
                 sinceSweep: Date.now() - ioLastEnd,
                 lastCost: ioLastCost, entries: out };
      };
    } catch (e) { }

    def('IntersectionObserver', IO);
    def('IntersectionObserverEntry', IOEntry);
  }
})
