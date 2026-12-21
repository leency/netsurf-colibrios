/* ---- Web Animations: getAnimations() and animate() ------------------ *
 *
 * This engine does not animate -- a CSS animation resolves to its resting
 * keyframe -- so the honest answers here are "nothing is running" and "your
 * animation is already over". What matters is that the answers EXIST.
 *
 * Reveal code does not feature-test these. chatgpt.com's streamed-answer
 * runtime is the case that forced them: it wraps each new word in a
 * <span data-streaming-word>, starts a fade with el.animate(), and unwraps
 * the span again when the animation finishes --
 *
 *     let r = e.getAnimations({subtree: n}).filter(a => a.playState === 'running')
 *     if (r.length === 0) { unwrap(); return }
 *     Promise.allSettled(r.map(a => a.finished)).then(() => unwrap())
 *
 * -- three unguarded calls deep inside a requestAnimationFrame callback,
 * where a TypeError does not reach the page. Without them the answer stops
 * being revealed halfway and the wrappers never come off; some of them are
 * left at `opacity: 0` by the code that expected an animation to raise it.
 *
 * So: getAnimations() is an empty list, and animate() returns an animation
 * that finishes on the next microtask. NOT synchronously: the caller gets
 * the object back first and only then hangs its handlers on it --
 *
 *     this.animation = this.el.animate({height: [a, b]}, {duration: 100});
 *     this.animation.onfinish = () => { this.el.open = open; ... };
 *
 * -- which is brave.com's <details> accordion (4-details-summary-animation
 * .js). It pins an inline height, flips `open`, and relies on onfinish to
 * clear the height again; an animation whose onfinish never fires leaves
 * every card stuck at the height of its <summary>, and the click handler
 * has preventDefault()ed the native toggle, so nothing ever opens or
 * closes. `onfinish`, addEventListener('finish') and `.finished` are three
 * spellings of one moment and all of them fire off that one microtask. The
 * final keyframe is applied only for `fill: forwards|both`, which is what
 * "keeps its end state" means -- the default `fill: none` snaps back, and
 * the callers that set an inline style before animating are the same ones
 * that clear it on finish. See NoopAnimation.prototype._applyFinal().
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, defOn = nsk.defOn, describe = nsk.describe,
      warn = nsk.warn;

  if (typeof Element !== 'function' ||
      typeof Element.prototype.getAnimations === 'function') {
    return;
  }

  /* Promise as it is NOW, not read off `global` per call. These methods
   * sit on heap-shared prototypes, and if one ever outlives the realm
   * that installed it, that realm's global has been stripped and
   * `global.Promise` is undefined -- paypal.com's framer-motion then got
   * `undefined has no properties` out of animate() and left the whole
   * page at opacity:0 (2026-09-23). The captured constructor survives
   * the strip. */
  var PromiseCtor = global.Promise;

  function fire(anim, type) {
    var ev = { type: type, target: anim, currentTarget: anim,
               currentTime: anim.currentTime, timelineTime: 0 };
    var handler = anim['on' + type];
    if (typeof handler === 'function') {
      try { handler.call(anim, ev); }
      catch (e) { warn('animation ' + type + ' handler: ' + describe(e)); }
    }
    var list = anim._listeners[type];
    if (list) {
      list = list.slice();
      for (var i = 0; i < list.length; i++) {
        try { list[i].call(anim, ev); }
        catch (e) { warn('animation ' + type + ' listener: ' + describe(e)); }
      }
    }
  }

  /* The final keyframe, as a plain property -> value map.
   *
   * Both spellings the spec takes:
   *
   *     el.animate([{opacity: 1}, {opacity: 0}], opts)   // list
   *     el.animate({opacity: [1, 0], height: [a, b]}, opts)  // object
   *
   * Timing keys that ride along in a keyframe (offset, easing,
   * composite) are not properties and are dropped. */
  function finalFrame(frames) {
    var out = null, keys, key, val, i, last;

    if (frames === null || typeof frames !== 'object') {
      return null;
    }

    if (typeof frames.length === 'number') {
      if (frames.length === 0) {
        return null;
      }
      last = frames[frames.length - 1];
      if (last === null || typeof last !== 'object') {
        return null;
      }
      keys = Object.keys(last);
      for (i = 0; i < keys.length; i++) {
        key = keys[i];
        if (key === 'offset' || key === 'easing' ||
            key === 'composite' || key === 'computedOffset') {
          continue;
        }
        (out || (out = {}))[key] = last[key];
      }
      return out;
    }

    keys = Object.keys(frames);
    for (i = 0; i < keys.length; i++) {
      key = keys[i];
      if (key === 'offset' || key === 'easing' ||
          key === 'composite' || key === 'iterationComposite') {
        continue;
      }
      val = frames[key];
      if (val !== null && typeof val === 'object' &&
          typeof val.length === 'number') {
        if (val.length === 0) {
          continue;
        }
        val = val[val.length - 1];
      }
      (out || (out = {}))[key] = val;
    }
    return out;
  }

  /* CSSOM spelling for a keyframe's property name: `backgroundColor` ->
   * `background-color`, `--x` and `-webkit-x` as they are. */
  function frameCssName(prop) {
    var s;

    if (prop.charAt(0) === '-') {
      return prop;
    }
    s = prop.replace(/[A-Z]/g, function (c) {
      return '-' + c.toLowerCase();
    });
    if (s.indexOf('webkit-') === 0 || s.indexOf('moz-') === 0 ||
        s.indexOf('ms-') === 0 || s.indexOf('o-') === 0) {
      s = '-' + s;
    }
    return s;
  }

  function fillsForwards(options) {
    var fill;

    if (options === null || typeof options !== 'object') {
      return false;
    }
    fill = options.fill;
    return fill === 'forwards' || fill === 'both';
  }

  function NoopAnimation(target, frames, options) {
    var self = this;
    this.effect = null;
    this.timeline = null;
    this.id = '';
    this.pending = false;
    this.playState = 'running';
    this.replaceState = 'active';
    this.playbackRate = 1;
    this.startTime = 0;
    this.currentTime = 0;
    this.onfinish = null;
    this.oncancel = null;
    this.onremove = null;
    this._target = target;
    this._listeners = {};
    this._done = false;
    this._final = finalFrame(frames);
    this._fill = fillsForwards(options);
    this._applied = null;
    this.ready = PromiseCtor.resolve(this);
    this.finished = new PromiseCtor(function (resolve, reject) {
      self._resolve = resolve;
      self._reject = reject;
    });
    /* Swallow the rejection a cancel() produces when nobody is waiting on
     * .finished -- the spec rejects it, but an unhandled-rejection warning
     * per cancelled animation is noise. */
    this.finished.then(null, function () {});
    PromiseCtor.resolve().then(function () { self.finish(); });
  }

  /* `fill: forwards|both` means the animation KEEPS its end state after it
   * finishes, and that state is the whole point of the animation for a
   * caller that sets no style of its own.
   *
   * duolingo.com's splash is what forced this. Its two modal backdrops
   * (`._1ATOC`, `position: fixed; inset: 0; background: rgb(0,0,0,.4)`)
   * are always in the page, and what makes them invisible is
   *
   *     el.animate([{opacity: 1}, {opacity: 0}],
   *                {duration: 300, fill: 'forwards'})
   *
   * -- no class, no inline style, nothing in the sheet. An animation that
   * finishes without applying its last keyframe left both backdrops at
   * their CSS `opacity: 1`, and the whole page rendered under 58% of
   * black: dark green logo, grey paper, grey buttons.
   *
   * Only the forwards fills are applied. The default `fill: none` really
   * does snap back to the unanimated style when it ends -- the callers
   * that pin an inline style before animating (brave.com's <details>
   * accordion) clear it in their own onfinish and must not find ours
   * underneath. */
  NoopAnimation.prototype._applyFinal = function () {
    var f = this._final, st = null, keys, i, name, value;

    if (f === null || this._target === null ||
        this._target === undefined) {
      return;
    }
    try { st = this._target.style; } catch (e) { return; }
    if (st === null || st === undefined ||
        typeof st.setProperty !== 'function') {
      return;
    }
    this._applied = this._applied || {};
    keys = Object.keys(f);
    for (i = 0; i < keys.length; i++) {
      name = frameCssName(keys[i]);
      value = f[keys[i]];
      try {
        /* What was there before, so a cancel can put it back. */
        if (!Object.prototype.hasOwnProperty.call(this._applied, name)) {
          this._applied[name] = st.getPropertyValue(name);
        }
        st.setProperty(name,
                value === null || value === undefined ? '' : String(value));
      } catch (e) {
        warn('animation fill ' + name + ': ' + describe(e));
      }
    }
  };
  NoopAnimation.prototype._removeFinal = function () {
    var a = this._applied, st = null, keys, i;

    if (a === null || this._target === null ||
        this._target === undefined) {
      return;
    }
    this._applied = null;
    try { st = this._target.style; } catch (e) { return; }
    if (st === null || st === undefined ||
        typeof st.setProperty !== 'function') {
      return;
    }
    keys = Object.keys(a);
    for (i = 0; i < keys.length; i++) {
      try { st.setProperty(keys[i], a[keys[i]]); }
      catch (e) { }
    }
  };
  NoopAnimation.prototype.finish = function () {
    if (this._done) {
      return;
    }
    this._done = true;
    this.playState = 'finished';
    if (this._fill) {
      this._applyFinal();
    }
    this._resolve(this);
    fire(this, 'finish');
  };
  NoopAnimation.prototype.cancel = function () {
    if (this._done) {
      /* A cancel after the fill was applied takes it back off: the
       * animation no longer has an effect on the element. */
      this._removeFinal();
      return;
    }
    this._done = true;
    this.playState = 'idle';
    this.currentTime = null;
    this._reject(new Error('AbortError'));
    fire(this, 'cancel');
  };
  NoopAnimation.prototype.play = function () {};
  NoopAnimation.prototype.pause = function () {};
  NoopAnimation.prototype.reverse = function () {};
  NoopAnimation.prototype.persist = function () {};
  /* commitStyles() writes the animated style into the element's own
   * inline style -- which is exactly the end state, whatever the fill
   * says. Callers use it to keep a fill: none animation's result. */
  NoopAnimation.prototype.commitStyles = function () {
    this._applyFinal();
  };
  NoopAnimation.prototype.updatePlaybackRate = function () {};
  NoopAnimation.prototype.addEventListener = function (type, cb) {
    if (typeof cb !== 'function') {
      return;
    }
    /* Attached after the fact -- the older idiom for .finished -- still
     * hears about a finish that already happened. */
    if (type === 'finish' && this._done && this.playState === 'finished') {
      var self = this;
      PromiseCtor.resolve().then(function () {
        try { cb.call(self, { type: 'finish', target: self }); }
        catch (e) { warn('animation finish listener: ' + describe(e)); }
      });
      return;
    }
    (this._listeners[type] || (this._listeners[type] = [])).push(cb);
  };
  NoopAnimation.prototype.removeEventListener = function (type, cb) {
    var list = this._listeners[type];
    if (!list) {
      return;
    }
    var i = list.indexOf(cb);
    if (i >= 0) {
      list.splice(i, 1);
    }
  };
  NoopAnimation.prototype.dispatchEvent = function () { return true; };

  def('Animation', NoopAnimation);

  function noAnimations() {
    return [];
  }

  defOn(Element.prototype, 'getAnimations', noAnimations);
  defOn(Element.prototype, 'animate', function (frames, options) {
    return new NoopAnimation(this, frames, options);
  });

  if (typeof Document === 'function') {
    defOn(Document.prototype, 'getAnimations', noAnimations);
  }
  if (typeof global.ShadowRoot === 'function' &&
      global.ShadowRoot.prototype) {
    defOn(global.ShadowRoot.prototype, 'getAnimations', noAnimations);
  }
})
