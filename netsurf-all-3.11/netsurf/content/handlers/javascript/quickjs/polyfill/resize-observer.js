/* ---- ResizeObserver ---------------------------------------------- *
 *
 * Driven by the engine's own post-layout notification (`__nsreflow`,
 * armed through Window::__nsLayoutNotify), so a callback runs when a box
 * has actually changed size and at no other time. That is the whole
 * point of the API and the reason not to leave it a no-op: the thing a
 * page installs when ResizeObserver is missing is a 100ms sweep of
 * getBoundingClientRect over every observed element, and on paypal.com
 * that sweep never went quiet -- see the IntersectionObserver note
 * below for the same failure.
 *
 * Sizes come from getBoundingClientRect, which is the border box; the
 * content box is derived from it with the computed padding and border,
 * because there is no other way to ask for it here. If the computed
 * style cannot be read the two are reported the same, which is right
 * for the majority of observed elements (no padding, no border) and
 * wrong by that much for the rest.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, needsCtor = nsk.needsCtor,
      nsRectsOf = nsk.nsRectsOf, nsSetTimeout = nsk.nsSetTimeout,
      warn = nsk.warn, withCallback = nsk.withCallback;

  if (needsCtor('ResizeObserver', withCallback)) {
    var roObservers = [];
    var roSweepSeq = 0;		/* grouping tag; see roCheckAll */
    var roArmed = false;

    /* Turn the engine notification on, once, when something is first
     * observed -- not at load: a page that never resizes anything should
     * not pay for a dispatch after every layout. */
    function roArm() {
      if (roArmed) {
        return;
      }
      roArmed = true;

      try {
        if (typeof global.__nsLayoutNotify === 'function') {
          global.__nsLayoutNotify(true);
        }
      } catch (e) {
        warn('ResizeObserver: could not arm the layout notification: ' +
             describe(e));
      }
      try {
        if (typeof global.addEventListener === 'function') {
          global.addEventListener('__nsreflow', roSchedule);
          /* A window resize reaches the observers through the reflow it
           * causes, but a page that only listens for `resize` (and so
           * never triggers one) still deserves the answer. */
          global.addEventListener('resize', roSchedule);
        }
      } catch (e2) { }
    }

    /* One delivery per batch of reflows, not one per reflow.
     *
     * The spec runs the resize loop once per FRAME; we were running it on
     * every `__nsreflow`, and a page settling its images produces reflows
     * in bursts -- bbc.com's post-load window: 109 roCheckAll passes in
     * ~35s, 7.5s of pure measurement, and every pass that finds a change
     * wakes React (one pass measured 4.3s because the page re-rendered
     * inside it). Coalescing collapses a burst into a single delivery,
     * which is both cheaper and closer to the spec. The delay is a frame
     * rather than 0ms so that a rebox's own reflow and the reflow of the
     * work it triggers land in the same pass. */
    var roScheduled = false;
    var roDeliv = 0;

    function roSchedule() {
      if (roScheduled) {
        return;
      }
      roScheduled = true;
      nsSetTimeout(function () {
        roScheduled = false;
        roCheckAll();
      }, 16);
    }

    function roPx(value) {
      var n = parseFloat(value);

      return (typeof n === 'number' && n === n) ? n : 0;
    }

    /* Border box and content box for an element, in CSS pixels.
     *
     * The border box arrives from the caller (the single getClientRects()
     * call that also answered "is there a box at all") -- measuring again
     * here doubled the per-check cost, and every measure call walks the
     * engine's style-flush path. */
    function roMeasure(el, r) {
      var cs = null;
      var bw = 0, bh = 0, cw, ch;

      if (r) {
        bw = r.width || 0;
        bh = r.height || 0;
      }
      cw = bw;
      ch = bh;

      try {
        if (typeof global.getComputedStyle === 'function' && el) {
          cs = global.getComputedStyle(el);
        }
      } catch (e2) { }

      if (cs) {
        cw = bw - roPx(cs.paddingLeft) - roPx(cs.paddingRight) -
             roPx(cs.borderLeftWidth) - roPx(cs.borderRightWidth);
        ch = bh - roPx(cs.paddingTop) - roPx(cs.paddingBottom) -
             roPx(cs.borderTopWidth) - roPx(cs.borderBottomWidth);
        if (cw < 0) { cw = 0; }
        if (ch < 0) { ch = 0; }
      }

      return { borderWidth: bw, borderHeight: bh,
               contentWidth: cw, contentHeight: ch,
               x: r ? (r.left || 0) : 0, y: r ? (r.top || 0) : 0 };
    }

    function ResizeObserverSize(w, h) {
      this.inlineSize = w;
      this.blockSize = h;
    }

    function ResizeObserverEntry(target, m) {
      this.target = target;
      /* contentRect is positioned at the padding edge, so its x/y are the
       * padding, not the element's position -- but the port cannot see
       * the padding offsets separately from getComputedStyle, and every
       * caller reads width/height. */
      this.contentRect = {
        x: 0, y: 0, top: 0, left: 0,
        width: m.contentWidth, height: m.contentHeight,
        right: m.contentWidth, bottom: m.contentHeight
      };
      this.borderBoxSize = [new ResizeObserverSize(m.borderWidth,
                                                   m.borderHeight)];
      this.contentBoxSize = [new ResizeObserverSize(m.contentWidth,
                                                    m.contentHeight)];
      this.devicePixelContentBoxSize = this.contentBoxSize;
    }

    /* Look at every observed element and deliver what changed.
     *
     * Only a changed size is reported, which is both the spec's rule and
     * what stops a callback that writes style from looping: the write
     * causes a reflow, the reflow calls back in here, and the second pass
     * finds the same size and delivers nothing. */
    /* Has anything been laid out yet?
     *
     * Scripts run during parsing, before the first layout, and every box
     * measures 0x0 then. Delivering that as an element's first observation
     * is not merely useless: it is the ONE observation many callers act on
     * -- a chart sizes its canvas from it -- and 0x0 is a size they cannot
     * come back from. The engine reports the age of the first layout, and
     * a negative age means there has not been one. */
    function roLaidOut() {
      if (typeof global.__nsFirstPaintAgo !== 'function') {
        return true;          /* no way to ask: assume yes, as before */
      }
      try {
        return global.__nsFirstPaintAgo() >= 0;
      } catch (e) {
        return true;
      }
    }

    /* One measuring call per target: getClientRects() is empty exactly
     * when there is no box -- unlaid, mid re-box, display:none -- while a
     * real zero-sized element still yields one (zero-area) rect. The
     * distinction is what kills the feedback loop this polyfill used to
     * drive (during a re-box every observed element transiently measures
     * 0x0, so each re-box delivered an X->0 wave and the reflow after it
     * a 0->X wave; React re-rendered every observed card twice per
     * re-box and the re-renders scheduled the next one -- ~70 of a 102s
     * bbc.com load). An element between boxes is not a resize: hold its
     * last state, say nothing, and let the reflow that rebuilds the box
     * call back in here. (Deviation from spec: an element that loses its
     * box for good -- display:none -- never gets its 0x0 delivery; the
     * safe side here.) The same measurement then IS the border box, so the
     * check costs no second engine round-trip -- nsRectsOf() answers both
     * questions for the whole registry at once. */
    function roCheckAll() {
      if (!roLaidOut()) {
        /* Nothing to measure yet. The reflow that ends the first layout
         * calls back in here, and that is the first observation. */
        return;
      }

      /* One measuring call for every target of every observer, up front.
       * Measuring them one at a time cost 1.5 s a pass on youtube's search
       * results.
       *
       * The pairs are SNAPSHOTTED with their rects rather than re-walked by
       * index: a callback delivered below is page code and routinely calls
       * observe()/unobserve()/disconnect(), which mutates _targets while the
       * delivery loop is still running. Indexing a flat rect array by
       * position then hands the following observers each other's sizes. */
      var pairs = [];
      var els = [];
      var i;

      roObservers.forEach(function (obs) {
        obs._targets.forEach(function (rec) {
          pairs.push({ obs: obs, rec: rec, box: null });
          els.push(rec.el);
        });
      });

      var boxes = nsRectsOf(els);
      var byObs = [];

      for (i = 0; i < pairs.length; i++) {
        pairs[i].box = boxes[i];
      }

      /* Group by observer, keeping the order targets were added in.
       * Tagged, not scanned: the linear byObs search per pair was
       * O(pairs x observers) and the single hottest JS line of the
       * airbnb scroll profile (an observer per card, hundreds of each).
       * Same shape as ioEvaluate's grouping and IO.observe's dup-check. */
      roSweepSeq++;
      pairs.forEach(function (p) {
        if (p.obs._grpSeq === roSweepSeq) {
          byObs[p.obs._grpIdx].items.push(p);
          return;
        }
        p.obs._grpSeq = roSweepSeq;
        p.obs._grpIdx = byObs.length;
        byObs.push({ obs: p.obs, items: [p] });
      });

      byObs.forEach(function (grp) {
        var obs = grp.obs;
        var entries = [];

        grp.items.forEach(function (p) {
          var rec = p.rec;
          var box = p.box;

          if (box === null || box === undefined) {
            /* Between boxes: not a resize. An unseen target keeps
             * waiting for its first real box; a seen one keeps its
             * last size. */
            return;
          }

          /* The content box needs getComputedStyle and eight property
           * reads off it -- nine more crossings per element, and the
           * dominant cost of this pass once the border boxes are batched.
           * A target whose BORDER box is unchanged is not being reported
           * anyway, so it does not need one: keep the content box that
           * was measured with it.
           *
           * (Deviation: padding that changes while the border box stays
           * put -- `box-sizing: border-box` with a fixed width -- is not
           * noticed. Nothing observed on a real page has done it, and the
           * alternative is paying for a computed style on every element
           * on every reflow.) */
          if (rec.seen &&
              box.width === rec.borderWidth &&
              box.height === rec.borderHeight) {
            return;
          }

          var m = roMeasure(rec.el, box);

          if (rec.seen &&
              m.borderWidth === rec.borderWidth &&
              m.borderHeight === rec.borderHeight &&
              m.contentWidth === rec.contentWidth &&
              m.contentHeight === rec.contentHeight) {
            return;
          }
          rec.seen = true;
          rec.borderWidth = m.borderWidth;
          rec.borderHeight = m.borderHeight;
          rec.contentWidth = m.contentWidth;
          rec.contentHeight = m.contentHeight;
          entries.push(new ResizeObserverEntry(rec.el, m));
        });

        if (entries.length === 0) {
          return;
        }
        /* A delivery is what wakes the page's framework, so the count of
         * deliveries (not of passes) is what explains a re-render storm:
         * bbc.com does 15 React waves post-load and this says how many of
         * them RO is responsible for. Budgeted. */
        if (roDeliv < 40) {
          roDeliv++;
          try {
            console.log('RODELIV n=' + entries.length +
                        ' targets=' + obs._targets.length);
          } catch (e0) { }
        }
        try {
          obs._cb(entries, obs);
        } catch (e) {
          warn('ResizeObserver callback threw: ' + describe(e));
        }
      });
    }

    var RO = function ResizeObserver(cb) {
      if (typeof cb !== 'function') {
        throw new TypeError('ResizeObserver requires a callback');
      }
      this._cb = cb;
      this._targets = [];
      roObservers.push(this);
    };

    RO.prototype.observe = function (el) {
      var self = this;
      var i;

      if (!el) {
        return;
      }
      for (i = 0; i < this._targets.length; i++) {
        if (this._targets[i].el === el) {
          return;
        }
      }
      this._targets.push({ el: el, seen: false });
      roArm();

      /* The spec delivers an initial observation for every newly observed
       * element, and code depends on it: a chart that only sizes itself
       * from the callback would never draw otherwise. COALESCED, not a
       * timer per observe(): bbc.com creates one single-target observer
       * per card and observes ~100 of them during mounting, and each of
       * these timers ran a full roCheckAll over every observer -- 91
       * passes, 3.7s, on one load. One scheduled pass covers every
       * observe() that landed before it. */
      roSchedule();
    };

    RO.prototype.unobserve = function (el) {
      var i;

      for (i = 0; i < this._targets.length; i++) {
        if (this._targets[i].el === el) {
          this._targets.splice(i, 1);
          return;
        }
      }
    };

    RO.prototype.disconnect = function () {
      this._targets = [];
    };

    def('ResizeObserver', RO);
    def('ResizeObserverEntry', ResizeObserverEntry);
    def('ResizeObserverSize', ResizeObserverSize);
  }
})
