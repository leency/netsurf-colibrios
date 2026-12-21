/* ---- observers --------------------------------------------------- */

/* MutationObserver, for real: the records come from the mutation events
 * libdom's core already dispatches out of _dom_node_attach_range(),
 * _dom_node_detach_range(), element attribute setting and CharacterData
 * writes. Those events bubble, so ONE listener on the observed node sees
 * every mutation in its subtree -- which is exactly the scope
 * MutationObserver needs, including for a detached tree, and it costs
 * nothing on nodes nobody observes (libdom walks the ancestor chain and
 * skips targets with no listener for the type).
 *
 * The handler only reads the DOM and appends to a queue: it runs re-entrantly,
 * from inside libdom's own attach/detach loop, so it must not mutate anything.
 * Callbacks are delivered later, from a microtask, which is both what the spec
 * says and what makes the re-entrancy safe.
 *
 * Sibling and parent state is captured in the handler rather than at delivery,
 * because it is only valid at dispatch time -- DOMNodeRemoved arrives with the
 * node already unlinked from its siblings' pointers but its own still intact,
 * and DOMCharacterDataModified arrives before the value is replaced.
 *
 * Two known differences from a browser, both benign for consumers:
 * inserting a fragment of N nodes yields N childList records with one
 * addedNode each instead of one record with N (libdom dispatches per node),
 * and during parsing delivery happens more often in smaller batches. No
 * record is ever lost or duplicated. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, needsCtor = nsk.needsCtor, nsMicrotask = nsk.nsMicrotask,
      withCallback = nsk.withCallback;

  if (needsCtor('MutationObserver', withCallback)) {
    /* [{target, regs: [{observer, options, mask}], have, handler, dirty}];
     * `have` is the MO_* bitmask of the events currently listened for. */
    var moHooks = [];
    /* The same hooks by target. Alpine.js re-observes every one of its
     * [x-data] roots after EACH DOM write it makes (mutateDom():
     * disconnect(), write, observe() x roots), and tomshardware.com has ~80
     * roots and made 121 such writes inside Alpine.start() -- a linear
     * search per observe() put this lookup at the top of the JS profile.
     * Keyed by wrapper identity, which is what the linear search compared
     * with === as well. */
    var moHookMap = (typeof global.Map === 'function') ? new global.Map() :
      null;
    var moQueued = [];      /* observers with records waiting for delivery */
    var moScheduled = false;
    /* Unused since delivery moved to nsMicrotask(); kept so the
     * shape of this block still reads as it did. */
    var moResolved = null;
    /* Hooks that may hold DOM listeners nobody registered for any more; see
     * moSync() for why they are trimmed from a microtask, not at once. */
    var moDirty = [];
    var moTrimScheduled = false;

    /* A real microtask if we have a real Promise; the Promise polyfill above
     * lands on setTimeout, which is a task, but ordering still holds. */
    function moMicrotask(fn) {
      nsMicrotask(fn);
    }

    /* Spec says NodeList. Scripts index it, read .length, and occasionally
     * call .item(); an array with item() satisfies all three. */
    function moNodeList() {
      var a = [];

      a.item = function (i) {
        return (i >= 0 && i < this.length) ? this[i] : null;
      };
      return a;
    }

    function MutationRecord(type, target) {
      this.type = type;
      this.target = target;
      this.addedNodes = moNodeList();
      this.removedNodes = moNodeList();
      this.previousSibling = null;
      this.nextSibling = null;
      this.attributeName = null;
      this.attributeNamespace = null;
      this.oldValue = null;
    }

    function moFindHook(target) {
      var hook;

      if (moHookMap !== null) {
        hook = moHookMap.get(target);
        return hook === undefined ? null : hook;
      }
      for (var i = 0; i < moHooks.length; i++) {
        if (moHooks[i].target === target) {
          return moHooks[i];
        }
      }
      return null;
    }

    function moAddHook(hook) {
      moHooks.push(hook);
      if (moHookMap !== null) {
        moHookMap.set(hook.target, hook);
      }
    }

    function moDropHook(hook) {
      var at = moHooks.indexOf(hook);

      if (at >= 0) {
        moHooks.splice(at, 1);
      }
      if (moHookMap !== null) {
        moHookMap['delete'](hook.target);
      }
    }

    /* The four mutation events a registration can want, as bits.
     *
     * This used to be a {DOMNodeInserted: true, ...} object built fresh on
     * every call, and both moSync() and moTrim() then walked it and the
     * hook's listener map with `for..in`. Alpine's mutateDom() re-observes
     * every [x-data] root after every DOM write, so tomshardware.com's ~80
     * roots x 121 writes ran that three times per root per write: ~29 000
     * object allocations and twice as many property enumerations, for a
     * listener set that never changed. `for..in` is the expensive shape --
     * it builds an enumerator and interns the key atoms -- and none of it
     * survived past the comparison it was built for. A bitmask answers the
     * same question with integer ops and no allocation at all, which is
     * what put moSync() at the top of the JS profile (35 of 480 samples,
     * 2026-09-05). */
    var MO_INS = 1, MO_REM = 2, MO_ATTR = 4, MO_CDATA = 8;
    var MO_BITS = ['DOMNodeInserted', 'DOMNodeRemoved', 'DOMAttrModified',
                   'DOMCharacterDataModified'];

    /* One registration's wanted events. Computed once, in observe(), and
     * kept on the registration: the options never change under it. */
    function moMaskFor(o) {
      var m = 0;

      if (o.childList) {
        m |= MO_INS | MO_REM;
      }
      if (o.attributes) {
        m |= MO_ATTR;
      }
      if (o.characterData) {
        m |= MO_CDATA;
      }
      return m;
    }

    /* Which mutation events this hook's registrations need. */
    function moWantMask(regs) {
      var m = 0, i;

      for (i = 0; i < regs.length; i++) {
        m |= regs[i].mask;
      }
      return m;
    }

    /* Attach/detach exactly the events in \a bits. Never called with 0. */
    function moListen(hook, bits, on) {
      var i;

      for (i = 0; i < 4; i++) {
        if (bits & (1 << i)) {
          if (on) {
            hook.target.addEventListener(MO_BITS[i], hook.handler, false);
          } else {
            hook.target.removeEventListener(MO_BITS[i], hook.handler,
                                            false);
          }
        }
      }
    }

    /* Bring a hook's DOM listeners in line with its registrations.
     *
     * Adding is immediate: a script that does observe() and then mutates in
     * the same turn expects the record, so the listener has to be there
     * before observe() returns. Removing is NOT -- it waits for a microtask,
     * and the reason is the disconnect()/observe() churn above: with
     * removal done here, every Alpine mutateDom() tore all four listeners
     * off every root and put them straight back, 29 337 addEventListener
     * plus 29 028 removeEventListener calls (3.8 s of binding crossings)
     * for a page whose listener set never actually changed. Deferred, the
     * re-observe finds the listeners still in place and adds nothing, and
     * the trim finds nothing surplus. A listener that outlives its
     * registrations for the rest of the turn is harmless: the handler walks
     * hook.regs, which IS current, so it records nothing. */
    function moSync(hook) {
      var want = moWantMask(hook.regs);
      var have = hook.have;

      /* What the deferral above buys, stated as one comparison: the
       * re-observe half of every mutateDom() asks for exactly the events
       * already attached, and now says so without allocating or
       * enumerating anything. `want !== 0` keeps a hook whose last
       * registration just went away out of the fast path -- that one still
       * has to be queued for the trim, which is what forgets it. */
      if (want === have && want !== 0) {
        return;
      }

      if ((want & ~have) !== 0) {
        moListen(hook, want & ~have, true);
        hook.have = have = have | want;
      }

      if (((have & ~want) !== 0 || hook.regs.length === 0) && !hook.dirty) {
        hook.dirty = true;
        moDirty.push(hook);
        if (!moTrimScheduled) {
          moTrimScheduled = true;
          moMicrotask(moTrim);
        }
      }
    }

    /* The deferred half of moSync(): drop the listeners no registration
     * wants any more, and forget hooks left with no registrations. */
    function moTrim() {
      var batch = moDirty;
      var i, hook, want, drop;

      moDirty = [];
      moTrimScheduled = false;

      for (i = 0; i < batch.length; i++) {
        hook = batch[i];
        hook.dirty = false;
        want = moWantMask(hook.regs);
        drop = hook.have & ~want;
        if (drop !== 0) {
          moListen(hook, drop, false);
          hook.have &= want;
        }
        if (hook.regs.length === 0) {
          moDropHook(hook);
        }
      }
    }

    /* One registration's view of one mutation event, or null if this
     * registration is not interested in it. */
    function moRecordFor(reg, target, evt) {
      var o = reg.options;
      var type = evt.type;
      var rec, node, parent, name;

      if (type === 'DOMNodeInserted' || type === 'DOMNodeRemoved') {
        if (!o.childList) {
          return null;
        }
        parent = evt.relatedNode;
        /* Without subtree, only the observed node's own child list counts:
         * the mutation reached us by bubbling, so its parent may be any
         * descendant. */
        if (!o.subtree && parent !== target) {
          return null;
        }
        node = evt.target;
        /* DOM Level 2 says an Attr is a Node, and libdom means it: adding or
         * removing an attribute dispatches DOMNodeInserted/DOMNodeRemoved at
         * the Attr node with the element as relatedNode (element.c), on top of
         * DOMAttrModified. Recording those as childList would report every
         * setAttribute() of a new attribute as a phantom child of the element.
         * Attribute changes are the "attributes" record below. */
        if (node.nodeType === 2) {
          return null;
        }
        rec = new MutationRecord('childList', parent);
        if (type === 'DOMNodeInserted') {
          rec.addedNodes.push(node);
        } else {
          rec.removedNodes.push(node);
        }
        rec.previousSibling = node.previousSibling || null;
        rec.nextSibling = node.nextSibling || null;
        return rec;
      }

      if (type === 'DOMAttrModified') {
        if (!o.attributes) {
          return null;
        }
        node = evt.target;
        if (!o.subtree && node !== target) {
          return null;
        }
        name = evt.attrName;
        if (o.attributeFilter !== null &&
            o.attributeFilter.indexOf(name) < 0) {
          return null;
        }
        rec = new MutationRecord('attributes', node);
        rec.attributeName = name;
        /* attrChange 2 is ADDITION: there was no previous value, and the
         * spec wants null there rather than the empty string. */
        if (o.attributeOldValue && evt.attrChange !== 2) {
          rec.oldValue = evt.prevValue;
        }
        return rec;
      }

      if (type === 'DOMCharacterDataModified') {
        if (!o.characterData) {
          return null;
        }
        node = evt.target;
        if (!o.subtree && node !== target) {
          return null;
        }
        rec = new MutationRecord('characterData', node);
        if (o.characterDataOldValue) {
          rec.oldValue = evt.prevValue;
        }
        return rec;
      }

      return null;
    }

    function moEnqueue(observer, rec) {
      observer._records.push(rec);
      if (moQueued.indexOf(observer) < 0) {
        moQueued.push(observer);
      }
      if (!moScheduled) {
        moScheduled = true;
        moMicrotask(moDeliver);
      }
    }

    function moDeliver() {
      var batch = moQueued;
      var i, observer, records;

      moScheduled = false;
      moQueued = [];

      for (i = 0; i < batch.length; i++) {
        observer = batch[i];
        records = observer._records;
        observer._records = [];
        if (records.length === 0) {
          continue;
        }
        /* A throwing callback must not take the other observers with it,
         * nor escape into libdom. */
        try {
          observer._cb.call(observer, records, observer);
        } catch (e) {
          if (global.console && global.console.error) {
            global.console.error('MutationObserver callback threw: ' + e);
          }
        }
      }
    }

    function moHandler(hook) {
      return function (evt) {
        /* hook.regs can be mutated by a callback, but callbacks run from a
         * microtask, never from here -- so a plain index walk is safe. */
        for (var i = 0; i < hook.regs.length; i++) {
          var rec = moRecordFor(hook.regs[i], hook.target, evt);

          if (rec !== null) {
            moEnqueue(hook.regs[i].observer, rec);
          }
        }
      };
    }

    function moNormalise(options) {
      var o = options || {};
      var filter = o.attributeFilter;
      var out = {
        childList: !!o.childList,
        subtree: !!o.subtree,
        attributeOldValue: !!o.attributeOldValue,
        characterDataOldValue: !!o.characterDataOldValue,
        attributeFilter: null
      };
      var i;

      /* attributes and characterData default to true when only their
       * companion option was given. */
      out.attributes = (o.attributes === undefined) ?
        (o.attributeOldValue !== undefined || filter !== undefined) :
        !!o.attributes;
      out.characterData = (o.characterData === undefined) ?
        (o.characterDataOldValue !== undefined) :
        !!o.characterData;

      if (o.attributes === false &&
          (o.attributeOldValue !== undefined || filter !== undefined)) {
        throw new TypeError('MutationObserver.observe: attributeOldValue ' +
                            'or attributeFilter given with attributes false');
      }
      if (o.characterData === false && o.characterDataOldValue !== undefined) {
        throw new TypeError('MutationObserver.observe: ' +
                            'characterDataOldValue given with ' +
                            'characterData false');
      }
      if (!out.childList && !out.attributes && !out.characterData) {
        throw new TypeError('MutationObserver.observe: at least one of ' +
                            'childList, attributes or characterData ' +
                            'must be true');
      }

      if (filter !== undefined && filter !== null) {
        out.attributeFilter = [];
        for (i = 0; i < filter.length; i++) {
          out.attributeFilter.push(String(filter[i]));
        }
      }
      return out;
    }

    var MO = function MutationObserver(cb) {
      if (typeof cb !== 'function') {
        throw new TypeError('MutationObserver requires a callback');
      }
      this._cb = cb;
      this._records = [];
      this._regs = [];       /* [{hook, reg}] */
    };

    MO.prototype.observe = function (target, options) {
      var o = moNormalise(options);
      var hook, reg, i;

      if (target === null || target === undefined ||
          typeof target.addEventListener !== 'function') {
        throw new TypeError('MutationObserver.observe: target is not a Node');
      }

      hook = moFindHook(target);
      if (hook === null) {
        hook = { target: target, regs: [], have: 0, handler: null,
                 dirty: false };
        hook.handler = moHandler(hook);
        moAddHook(hook);
      }

      /* Observing an already-observed target replaces that registration's
       * options rather than adding a second one. */
      for (i = 0; i < hook.regs.length; i++) {
        if (hook.regs[i].observer === this) {
          this._dropReg(hook.regs[i]);
          break;
        }
      }

      reg = { observer: this, options: o, mask: moMaskFor(o) };
      hook.regs.push(reg);
      this._regs.push({ hook: hook, reg: reg });
      moSync(hook);
    };

    MO.prototype._dropReg = function (reg) {
      var i, at;

      for (i = 0; i < this._regs.length; i++) {
        if (this._regs[i].reg !== reg) {
          continue;
        }
        at = this._regs[i].hook.regs.indexOf(reg);
        if (at >= 0) {
          this._regs[i].hook.regs.splice(at, 1);
        }
        this._regs.splice(i, 1);
        return;
      }
    };

    MO.prototype.disconnect = function () {
      var mine = this._regs.slice(0), i, at;

      this._regs = [];
      for (i = 0; i < mine.length; i++) {
        at = mine[i].hook.regs.indexOf(mine[i].reg);
        if (at >= 0) {
          mine[i].hook.regs.splice(at, 1);
        }
        moSync(mine[i].hook);
      }

      /* Pending records are dropped, per spec. */
      this._records = [];
      at = moQueued.indexOf(this);
      if (at >= 0) {
        moQueued.splice(at, 1);
      }
    };

    MO.prototype.takeRecords = function () {
      var records = this._records;

      this._records = [];
      return records;
    };

    def('MutationObserver', MO);
    def('MutationRecord', MutationRecord);
  }
})
