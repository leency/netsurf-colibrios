/* ---- Element.attachShadow / shadowRoot ------------------------------ *
 *
 * The renderer already walks the flat tree (html/shadow.c): a host with a
 * `<template shadowrootmode>` child renders that template's children in
 * place of its own, and light children no <slot> claims are not rendered
 * at all. That machinery is driven entirely off the DOM and is re-run on
 * every box construction, so the imperative API is just a way to put the
 * template there from script -- no C side needed.
 *
 * Without it a custom element that renders into a shadow root renders into
 * ITSELF, and the markup it was supposed to replace stays visible next to
 * the new content. <relative-time> on Gitea showed both: the formatted
 * "3 days ago" AND the raw "2026-07-30 02:34:26 +00:00" it should have
 * hidden. */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn, section = nsk.section, warn = nsk.warn;

  if (typeof Element !== 'function' || Element.prototype === undefined) {
    return;
  }
  if (typeof Element.prototype.attachShadow === 'function') {
    return;
  }

  var SHADOW = '__ns_shadow_root';
  /* The wrapper handed to page script for a shadow root, and the way
   * back from it to the <template> that holds the content. See
   * equipShadowRoot(). */
  var WRAP = '__ns_shadow_wrap';
  var WRAP_TMPL = '__ns_shadow_tmpl';

  function findShadowTemplate(host) {
    var child;

    for (child = host.firstChild; child !== null && child !== undefined;
         child = child.nextSibling) {
      if (child.nodeType === 1 && child.nodeName === 'TEMPLATE' &&
          child.hasAttribute && child.hasAttribute('shadowrootmode')) {
        return child;
      }
    }
    return null;
  }

  /* ---- the host's child list, without its shadow root ------------------
   *
   * The root is a CHILD of its host here, and a real shadow root is not:
   * `host.childNodes` in a browser is the light DOM and nothing else. Lit's
   * rpl-number (reddit's vote count) decides how to render on exactly that
   *
   *	get hasSlottedContent() { return Array.from(this.childNodes)
   *	                          .some(({nodeType}) => nodeType !== 8) }
   *
   * and with the template counted it believed the server had slotted a
   * number in, skipped formatting its own, and rendered a bare <slot> --
   * which projected nothing, so every post had an empty gap between its
   * arrows. The probe read childNodes=[template], formatted="".
   *
   * Only the list-shaped accessors are covered, and only on hosts. The
   * sibling walk (firstChild/nextSibling) stays native: findShadowTemplate
   * above and the slot code find the root through it, and a template's own
   * child list is empty, so a walker stepping onto it collects nothing. */
  var HOST_HIDDEN = '__ns_shadow_host_hidden';

  function hideRootFromHost(host, root) {
    function light(elementsOnly) {
      var out = [];
      var c;

      for (c = host.firstChild; c !== null && c !== undefined;
           c = c.nextSibling) {
        if (c !== root && (!elementsOnly || c.nodeType === 1)) {
          out.push(c);
        }
      }
      out.item = function (i) {
        return this[i] || null;
      };
      return out;
    }

    function hostGet(name, getter) {
      try {
        Object.defineProperty(host, name, {
          get: getter, configurable: true
        });
      } catch (e) { /* - */ }
    }

    if (!host || host[HOST_HIDDEN]) {
      return;
    }
    try {
      Object.defineProperty(host, HOST_HIDDEN, {
        value: true, writable: true, configurable: true
      });
    } catch (e) {
      return;
    }

    hostGet('childNodes', function () { return light(false); });
    hostGet('children', function () { return light(true); });
    hostGet('childElementCount', function () { return light(true).length; });
    hostGet('firstElementChild', function () {
      var l = light(true);

      return l.length ? l[0] : null;
    });
    hostGet('lastElementChild', function () {
      var l = light(true);

      return l.length ? l[l.length - 1] : null;
    });
    try {
      Object.defineProperty(host, 'hasChildNodes', {
        value: function () { return light(false).length > 0; },
        writable: true, configurable: true
      });
    } catch (e) { /* - */ }
  }

  /* ---- making the template behave like a shadow root ------------------
   *
   * A shadow root here IS the `<template shadowrootmode>` element, and a
   * template's children do not live under the element: they are in its
   * content DocumentFragment. So every container operation performed on
   * the root reaches the wrong object. `root.querySelector(...)` searches
   * the template's own (always empty) child list and answers null, which
   * a caller cannot tell from "no such element"; `root.appendChild(node)`
   * parents the node where the flat-tree walk never looks, so it renders
   * nowhere; and getElementById is not on an element at all, so calling it
   * is a TypeError.
   *
   * PayPal's global nav is the case that made this compulsory. Its mount
   * does
   *
   *	const a = shadowRoot.getElementById('shadow-content-header');
   *
   * which threw -- out of the mount, out of the module's top-level try,
   * and into the page's REPLACED window.console, where it was swallowed
   * whole. Nothing appeared in the log; the visible result was a masthead
   * missing its "Business" item and an empty hero segment control, i.e.
   * the server's markup sitting there un-hydrated, with no clue as to why.
   *
   * These go on the root OBJECT, never on HTMLTemplateElement.prototype:
   * an ordinary template must keep answering as a template.
   */
  var EQUIPPED = '__ns_shadow_api';
  /* Marks a template's content fragment with the template it belongs to;
   * read by getRootNode() further down this section. */
  var FRAG_ROOT = '__ns_shadow_frag_root';

  function contentOf(root) {
    var frag;

    /* Callers inside this section pass the <template>; page script hands
     * back the wrapper equipShadowRoot() gave it. Both must resolve to the
     * same content fragment. */
    if (root && root[WRAP_TMPL]) {
      root = root[WRAP_TMPL];
    }

    try {
      frag = root.content || null;
    } catch (e) {
      return null;
    }

    /* Stamp the fragment with a way back to its template. Everything a
     * shadow root is given lands in this fragment, so a climb up
     * parentNode from shadow content dead-ends HERE -- the fragment has
     * no parent, and the template is not on the chain. getRootNode()
     * needs the template to answer with (that is what carries
     * `shadowrootmode`, and what `instanceof ShadowRoot` recognises), and
     * this is the only link back to it. libdom knows the relation
     * natively (dom_html_template_get_element(), which is how
     * css_parent_or_template() scopes shadow stylesheets), but nothing
     * exposes it to script. */
    if (frag && !frag[FRAG_ROOT]) {
      try {
        Object.defineProperty(frag, FRAG_ROOT, {
          value: root, writable: true, configurable: true
        });
      } catch (e2) {
        try { frag[FRAG_ROOT] = root; } catch (e3) { /* - */ }
      }
      /* `host` and `mode` on the FRAGMENT too, not only on the wrapper:
       * script that walks up from shadow content lands on the raw
       * fragment (`node.parentNode`), tests it with `instanceof
       * ShadowRoot` and continues at `.host`. floating-ui's
       * composed-offset-position polyfill is exactly that walk, and it
       * dead-ended here -- no host, so no positioned ancestor, so
       * reddit.com's "..." menu was placed against the window. */
      try {
        Object.defineProperty(frag, 'host', {
          configurable: true,
          get: function () {
            var t = this[FRAG_ROOT];
            return (t && t.parentNode) ? t.parentNode : null;
          }
        });
        Object.defineProperty(frag, 'mode', {
          configurable: true,
          get: function () {
            var t = this[FRAG_ROOT];
            return (t && t.getAttribute &&
                    t.getAttribute('shadowrootmode') === 'closed') ?
              'closed' : 'open';
          }
        });
      } catch (e4) { /* - */ }
    }

    return frag;
  }

  function equipShadowRoot(host, root) {
    var mode;
    var target;

    if (!root) {
      return root;
    }
    /* Cached on the HOST, never on the template.
     *
     * The template is what the wrapper points AT, so caching the wrapper
     * on the template makes a reference cycle between a DOM node and a JS
     * object -- and this bridge has no cycle collector. The first version
     * did exactly that and ibm.com's fixtures took the browser down in
     * dom_document_destroy(): 275 DukPointer objects survived the JS heap
     * close still held by C, and the teardown then freed a node twice
     * (2026-09-05, CRSTK dom_document_destroy < dom_node_finalise < free).
     * host -> wrapper -> template is the same association with no cycle in
     * it, and the host is where a lookup starts anyway. */
    if (host && host[WRAP]) {
      return host[WRAP];
    }

    /* The shadow root script is handed is a DISTINCT object from the
     * <template> that holds its content.
     *
     * It used to BE the template, with every container accessor defined
     * straight onto it. So from the moment anything read host.shadowRoot
     * -- Lit does that on every upgrade -- the light-DOM <template>
     * started answering firstChild/childNodes with the CONTENT fragment's
     * children, and a walk that stepped from the host through its light
     * children fell straight into the shadow tree. A component collecting
     * its own text the ordinary way came back carrying its whole
     * stylesheet: ibm.com's <c4d-content-block-heading> ends up holding a
     * 379,932-character text node -- its 82-character heading plus
     * 379,848 characters of Carbon CSS -- laid out as 11,651 lines of
     * 47px, so the document is 555,467px tall instead of ~12,000 and
     * every full re-box lays that out (2026-09-05: 35-68s of an ibm.com
     * load). tests/slotassign.html reproduces it in 275 characters: its
     * manual child walk collects 19 in a browser and the stylesheet here.
     *
     * The template stays the INTERNAL handle -- contentOf(), the slot
     * code and this function still take it, and findShadowTemplate()
     * still finds it in the light DOM -- and keeps the empty child list
     * libdom gives a template. Only what crosses into page script is the
     * wrapper. */
    if (typeof global.ShadowRoot === 'function' &&
        global.ShadowRoot.prototype) {
      target = Object.create(global.ShadowRoot.prototype);
    } else {
      /* The section above publishes the name and never reported failing,
       * so landing here is a fact worth having in the log rather than a
       * silent downgrade: on Object.prototype the wrapper inherits
       * nothing at all, and every interface method it is asked for has to
       * be one this function defined by hand. */
      warn('SHADOWPROTO no ShadowRoot ctor; wrapper on Object.prototype');
      target = Object.create(Object.prototype);
    }

    function putGet(name, getter) {
      try {
        Object.defineProperty(target, name, {
          get: getter, configurable: true
        });
      } catch (e) {
        /* a non-configurable inherited accessor is not ours to shadow */
      }
    }

    function put(name, value) {
      try {
        Object.defineProperty(target, name, {
          value: value, writable: true, configurable: true
        });
      } catch (e) {
        try { target[name] = value; } catch (e2) { /* - */ }
      }
    }

    /* The way back to the template, and the shape a shadow root reports:
     * a DocumentFragment, never a template. Set first so anything the
     * body below consults sees a complete object. */
    put(WRAP_TMPL, root);
    put('nodeType', 11);
    put('nodeName', '#document-fragment');
    if (host) {
      try {
        Object.defineProperty(host, WRAP, {
          value: target, writable: true, configurable: true
        });
      } catch (e) {
        try { host[WRAP] = target; } catch (e2) { /* - */ }
      }
      hideRootFromHost(host, root);
    }

    /* Matching by the id property rather than by a '#' + id selector:
     * an id is allowed characters a selector would have to escape, and
     * there is no CSS.escape here to do it with. */
    put('getElementById', function (id) {
      var frag = contentOf(root);
      var want = String(id);
      var els, i;

      if (frag === null) {
        return null;
      }
      if (typeof frag.getElementById === 'function') {
        return frag.getElementById(want);
      }
      if (typeof frag.querySelectorAll !== 'function') {
        return null;
      }
      els = frag.querySelectorAll('[id]');
      for (i = 0; i < els.length; i++) {
        if (els[i].id === want) {
          return els[i];
        }
      }
      return null;
    });

    put('querySelector', function (sel) {
      var frag = contentOf(root);

      return (frag !== null && typeof frag.querySelector === 'function') ?
               frag.querySelector(sel) : null;
    });

    put('querySelectorAll', function (sel) {
      var frag = contentOf(root);

      return (frag !== null &&
              typeof frag.querySelectorAll === 'function') ?
               frag.querySelectorAll(sel) : [];
    });

    /* The rest of the container API a component reaches for on its own
     * root. Missing, these fall through to HTMLTemplateElement's own
     * versions, which search the template ELEMENT's child list -- always
     * empty, because the content is in the fragment -- and answer "not
     * found" indistinguishably from a real absence.
     *
     * bbc.com's video player is the case that made this compulsory.
     * ToucanPlayer's layout does
     *
     *   const t = this.outerContainer;
     *   this.containerDiv = t.getElementsByClassName("video_layout_container")[0];
     *   this.seekGroup = e.getElementsByTagName("smp-seek-group")[0];
     *
     * and an undefined seekGroup only surfaces much later, as
     * "cannot read property 'style' of undefined" from a timer, three
     * frames deep in getControlsPositioning -- with no hint that a DOM
     * lookup was the thing that failed.
     */
    put('getElementsByTagName', function (name) {
      var frag = contentOf(root);

      return (frag !== null &&
              typeof frag.querySelectorAll === 'function') ?
               frag.querySelectorAll(String(name)) : [];
    });

    put('getElementsByClassName', function (cls) {
      var frag = contentOf(root);
      var parts, sel, i;

      if (frag === null || typeof frag.querySelectorAll !== 'function') {
        return [];
      }
      /* getElementsByClassName takes a space-separated set and matches
       * elements carrying ALL of them, which is a compound selector. */
      parts = String(cls).split(/\s+/);
      sel = '';
      for (i = 0; i < parts.length; i++) {
        if (parts[i]) {
          sel += '.' + parts[i];
        }
      }
      return sel ? frag.querySelectorAll(sel) : [];
    });

    put('contains', function (node) {
      var frag = contentOf(root);

      return (frag !== null && typeof frag.contains === 'function') ?
               frag.contains(node) : false;
    });

    /* EventTarget.
     *
     * A shadow root IS an EventTarget, and inheriting the interface is not
     * enough to be one here: this wrapper is a plain JS object, so the
     * native EventTarget.addEventListener would look for a dom node
     * private that it does not have. Nothing came down the chain at all
     * in the failing run: the engine names the receiver by walking up for
     * a constructor (js_describe_receiver), and it said "Object" -- so the
     * wrapper was sitting on Object.prototype, which is the fallback in
     * the Object.create() above when `global.ShadowRoot` is not a
     * function. No polyfill section reported failing, so why that name was
     * missing is still open; the SHADOWPROTO line below is there to say so
     * the next time it happens.
     *
     * github.com/facebook/lexical, 2026-09-16: include-fragment's
     * connectedCallback opens with `this.attachShadow({mode:"open"})`, and
     * GitHub's oncommand polyfill patches attachShadow to hang a capturing
     * click listener on whatever comes back --
     * `function b(e){e.addEventListener("click",h,!0)}`. "Object.
     * addEventListener is not a function" took the callback down before it
     * ever fetched, so every deferred fragment on the repo page stayed a
     * grey skeleton: the whole commit-message-and-time column beside the
     * file list, and eleven tool-tips with it.
     *
     * Delegated to the content fragment rather than to the host: the
     * fragment is the real parentNode of everything in the shadow tree, so
     * a bubbling event from shadow content passes through it and stops
     * there -- which is the same place the listener belongs on a real
     * ShadowRoot. The host is the fallback for a root whose content
     * fragment is not reachable. */
    (function () {
      function eventTargetOf() {
        var frag = contentOf(root);

        if (frag !== null &&
            typeof frag.addEventListener === 'function') {
          return frag;
        }
        return (host && typeof host.addEventListener === 'function') ?
                 host : null;
      }

      put('addEventListener', function (type, cb, opts) {
        var t = eventTargetOf();

        if (t) {
          t.addEventListener(type, cb, opts);
        }
      });

      put('removeEventListener', function (type, cb, opts) {
        var t = eventTargetOf();

        if (t) {
          t.removeEventListener(type, cb, opts);
        }
      });

      put('dispatchEvent', function (ev) {
        var t = eventTargetOf();

        return t ? t.dispatchEvent(ev) : false;
      });
    }());

    /* Markup and text.
     *
     * These came for free while the root WAS the template -- Element's own
     * innerHTML already reads and writes a template's content fragment --
     * and the wrapper has to hand them back explicitly. Missing them is not
     * a silent degradation: `root.innerHTML = '<style>..</style><slot>'` is
     * how Lit and most hand-written components build their tree, and on a
     * wrapper without the setter it quietly becomes an expando, so the
     * component ends up with an EMPTY shadow root and no error anywhere.
     *
     * innerHTML goes through the template element (that is where the
     * content-fragment special case lives); textContent through the
     * fragment, because a template's own textContent is deliberately empty
     * and a shadow root's is not. */
    Object.defineProperty(target, 'innerHTML', {
      configurable: true,
      get: function () {
        try {
          return root.innerHTML;
        } catch (e) {
          return '';
        }
      },
      set: function (v) {
        try {
          root.innerHTML = v;
        } catch (e) { /* - */ }
        scheduleSlotScan(root);
      }
    });

    Object.defineProperty(target, 'textContent', {
      configurable: true,
      get: function () {
        var frag = contentOf(root);

        return (frag !== null) ? frag.textContent : '';
      },
      set: function (v) {
        var frag = contentOf(root);

        if (frag !== null) {
          try {
            frag.textContent = v;
          } catch (e) { /* - */ }
        }
        scheduleSlotScan(root);
      }
    });

    put('replaceChild', function (fresh, old) {
      var frag = contentOf(root);

      return (frag !== null) ? frag.replaceChild(fresh, old) : old;
    });

    putGet('children', function () {
      var frag = contentOf(root);

      return (frag !== null && frag.children) ? frag.children : [];
    });

    putGet('childNodes', function () {
      var frag = contentOf(root);

      return (frag !== null && frag.childNodes) ? frag.childNodes : [];
    });

    putGet('childElementCount', function () {
      var frag = contentOf(root);

      return (frag !== null && frag.children) ? frag.children.length : 0;
    });

    putGet('firstChild', function () {
      var frag = contentOf(root);

      return (frag !== null) ? frag.firstChild : null;
    });

    putGet('lastChild', function () {
      var frag = contentOf(root);

      return (frag !== null) ? frag.lastChild : null;
    });

    putGet('firstElementChild', function () {
      var frag = contentOf(root);

      return (frag !== null) ? frag.firstElementChild : null;
    });

    putGet('lastElementChild', function () {
      var frag = contentOf(root);

      return (frag !== null) ? frag.lastElementChild : null;
    });

    put('appendChild', function (node) {
      var frag = contentOf(root);

      return (frag !== null) ? frag.appendChild(node) : node;
    });

    put('insertBefore', function (node, ref) {
      var frag = contentOf(root);

      return (frag !== null) ? frag.insertBefore(node, ref) : node;
    });

    put('removeChild', function (node) {
      var frag = contentOf(root);

      return (frag !== null) ? frag.removeChild(node) : node;
    });

    /* ParentNode: the inherited DocumentFragment ones are native and
     * refused this wrapper ("Illegal invocation") -- GitHub's
     * <relative-time> does root.replaceChildren(span) on every update. */
    ['append', 'prepend', 'replaceChildren'].forEach(function (name) {
      put(name, function () {
        var frag = contentOf(root);

        if (frag !== null) {
          frag[name].apply(frag, arguments);
        }
      });
    });

    /* `host` and `mode` are what a shadow root is most often asked for.
     * A declarative root never went through attachShadow, so it has
     * neither until now. */
    mode = (root.getAttribute &&
            root.getAttribute('shadowrootmode') === 'closed') ?
              'closed' : 'open';
    if (host) {
      put('host', host);
    }
    put('mode', mode);
    put(EQUIPPED, true);

    /* Stamp the fragment now rather than waiting for the first
     * appendChild: a component that renders its subtree with innerHTML
     * never calls one of the wrappers above, and getRootNode() would
     * still have nothing to follow. Hooking it for slotchange stamps it
     * as a side effect. Lit inserts through the fragment directly
     * (`marker.parentNode.insertBefore(...)`), not through the wrappers
     * above, so the fragment is the surface that matters. */
    hookSlotMutations(contentOf(root), root);
    if (host) {
      /* Light children appended after the shadow exists move the
       * assignment too. */
      hookSlotMutations(host, root);
    }
    scheduleSlotScan(root);

    return target;
  }

  defOn(Element.prototype, 'attachShadow', function (init) {
    var mode = (init && init.mode) ? String(init.mode) : 'open';
    var doc = this.ownerDocument || global.document;
    var root = this[SHADOW] || findShadowTemplate(this);

    if (root) {
      return equipShadowRoot(this, root);
    }

    root = doc.createElement('template');
    root.setAttribute('shadowrootmode', mode);
    /* The host's own children stay in the DOM -- the flat-tree walk skips
     * past them, which is exactly the spec's behaviour for light children
     * that no slot claims. */
    this.appendChild(root);

    try {
      Object.defineProperty(this, SHADOW, {
        value: root, writable: true, configurable: true
      });
    } catch (ignored) {
      this[SHADOW] = root;
    }

    return equipShadowRoot(this, root);
  });

  /* getRootNode(): the other half of the ShadowRoot story. Walking up with
   * parentNode until it runs out lands on the document even from inside a
   * shadow root, so a component asking which root it is in gets the wrong
   * answer -- and the usual follow-up, `root instanceof ShadowRoot`, then
   * reads false. Stopping at the emulated root fixes both. */
  if (typeof Node === 'function' && Node.prototype !== undefined &&
      typeof Node.prototype.getRootNode !== 'function') {
    defOn(Node.prototype, 'getRootNode', function (options) {
      var composed = !!(options && options.composed);
      var node = this;
      var parent, tmpl;

      while (node) {
        if (!composed && node.nodeType === 1 &&
            String(node.nodeName).toUpperCase() === 'TEMPLATE' &&
            node.hasAttribute && node.hasAttribute('shadowrootmode')) {
          /* The wrapper if one exists: that is the object the page was
           * given for this root, and identity is the whole point of the
           * `node.getRootNode() === this.shadowRoot` idiom. */
          return (node.parentNode &&
                  node.parentNode.__ns_shadow_wrap) || node;
        }

        /* The climb never passes THROUGH the template: its children live
         * in its content DocumentFragment, whose parentNode is null. So
         * the test above only ever fires for a node that is the template
         * itself. Everything actually inside a shadow root arrives here,
         * at the fragment, and the stamp equipShadowRoot() left on it is
         * the way across.
         *
         * Without this, script asking "which root am I in?" was told
         * "a DocumentFragment", `instanceof ShadowRoot` read false, and
         * a component that styles itself through its own shadow root
         * gave up before injecting anything. TrustArc's consent manager
         * is exactly that shape -- redhat.com's "more options" dialog
         * logged "Component is not inside a shadow root" and rendered
         * with no stylesheet at all, every heading and toggle at UA
         * defaults. */
        tmpl = (node.nodeType === 11) ? node[FRAG_ROOT] : null;
        if (tmpl) {
          if (!composed) {
            return (tmpl.parentNode &&
                    tmpl.parentNode.__ns_shadow_wrap) || tmpl;
          }
          /* composed: a shadow root is not a boundary, so carry on up
           * from the host. */
          node = tmpl;
        }

        parent = node.parentNode;
        if (!parent) {
          return node;
        }
        node = parent;
      }

      return this;
    });
  }

  if (Element.prototype.shadowRoot === undefined) {
    try {
      Object.defineProperty(Element.prototype, 'shadowRoot', {
        configurable: true,
        get: function () {
          var root = this[SHADOW] || findShadowTemplate(this);

          if (!root) {
            return null;
          }
          /* A closed root is not reachable from outside the element. */
          if (root.getAttribute('shadowrootmode') === 'closed') {
            return null;
          }
          /* A DECLARATIVE root reaches script for the first time here,
           * having never been through attachShadow, so this is where it
           * gets its container methods. */
          return equipShadowRoot(this, root);
        }
      });
    } catch (ignored) {
    }
  }

  /* ---- the <slot> API ------------------------------------------------ *
   *
   * The renderer assigns light children to slots itself (html/shadow.c),
   * but script has no way to ask about it: <slot> parses as an
   * HTMLUnknownElement, so `slot.assignedElements()` is not a function.
   * Reading its own light DOM back through the slot is what a component
   * does in connectedCallback, and the TypeError takes the whole callback
   * down -- the component does not render at all, rather than rendering
   * slightly wrong. GitHub's masthead and footer bundles are that shape.
   *
   * Computed from the DOM on demand rather than read back out of the C
   * side: the C assignment is filled in by the box-construction pass, so
   * a component asking during its own upgrade -- which is when they all
   * ask -- would be told nothing is assigned.
   *
   * `slotchange` is fired from here too (see scheduleSlotScan below):
   * the mutation paths a component actually uses -- Lit rendering into
   * the shadow fragment, script appending light children to the host --
   * are all polyfill-owned surfaces, so the event can tell the truth by
   * recomputing the assignment it just changed. Microsoft's design
   * system gates every optional wrapper on it: `renderUiShellBase()`
   * keeps `style="display:none"` until a `@slotchange` handler flips
   * `_uiShellBaseSlotEmpty`, so without the event the hero carousel's
   * slides, banner headings and card text blocks all rendered as empty
   * boxes around their own gradient.
   *
   * Not implemented: manual assignment via slot.assign(). */
  function isSlot(node) {
    return !!node && node.nodeType === 1 &&
      String(node.nodeName).toUpperCase() === 'SLOT';
  }

  function slotName(slot) {
    var name = (typeof slot.getAttribute === 'function') ?
                 slot.getAttribute('name') : null;

    return (name === null || name === undefined) ? '' : String(name);
  }

  /* The host whose light children this slot claims: up to the shadow root
   * the slot is in, then across to the element that root is attached to.
   * The climb dead-ends at the root's content fragment -- the template is
   * not on the parent chain -- so the FRAG_ROOT stamp is the way over. It
   * is always there by the time script holds a slot, because getting hold
   * of one means going through the root object that stamped it. */
  function slotHost(slot) {
    var node = slot;
    var tmpl;

    while (node) {
      if (node.nodeType === 11) {
        tmpl = node[FRAG_ROOT];
        return tmpl ? (tmpl.host || tmpl.parentNode || null) : null;
      }
      if (node.nodeType === 1 &&
          String(node.nodeName).toUpperCase() === 'TEMPLATE' &&
          node.hasAttribute && node.hasAttribute('shadowrootmode')) {
        return node.host || node.parentNode || null;
      }
      node = node.parentNode;
    }

    return null;
  }

  /* Mirrors attach_host() in html/shadow.c: an element goes to the slot
   * named by its `slot` attribute, everything else (text included) to the
   * default slot, and slot="" IS the default slot. */
  function slotClaims(slot, node) {
    var want;

    if (node.nodeType === 1) {
      want = (typeof node.getAttribute === 'function') ?
               node.getAttribute('slot') : null;
      want = (want === null || want === undefined) ? '' : String(want);
    } else if (node.nodeType === 3 || node.nodeType === 4) {
      want = '';
    } else {
      return false;
    }

    return want === slotName(slot);
  }

  function slotAssignedNodes(slot, flatten, depth) {
    var out = [];
    var host = slotHost(slot);
    /* The shadow root is a child of the host like any other, and being an
     * unnamed <template> it answers the default slot's claim -- so the
     * component would be handed its OWN root back among its light
     * children. attach_host() skips it by identity; so do we. */
    var root = host ? (host[SHADOW] || findShadowTemplate(host)) : null;
    var child, inner, i;

    for (child = host ? host.firstChild : null; child;
         child = child.nextSibling) {
      if (child !== slot && child !== root && slotClaims(slot, child)) {
        out.push(child);
      }
    }

    if (!flatten) {
      return out;
    }

    /* flatten: a slot nothing was assigned to renders its own children
     * instead, and one of those may be a slot in its turn. */
    if (out.length === 0) {
      for (child = slot.firstChild; child; child = child.nextSibling) {
        out.push(child);
      }
    }

    if (depth > 8) {
      return out;
    }

    for (i = 0; i < out.length; i++) {
      if (isSlot(out[i])) {
        inner = slotAssignedNodes(out[i], true, depth + 1);
        out.splice.apply(out, [i, 1].concat(inner));
        i += inner.length - 1;
      }
    }

    return out;
  }

  /* The other direction: which slot, if any, claims this node. Only a
   * direct child of a host can be assigned at all. */
  function assignedSlotOf(node) {
    var host = node.parentNode;
    var root, frag, slots, i;

    if (!host || host.nodeType !== 1) {
      return null;
    }
    root = host[SHADOW] || findShadowTemplate(host);
    if (!root || node === root) {
      return null;
    }
    frag = contentOf(root);
    if (!frag || typeof frag.querySelectorAll !== 'function') {
      return null;
    }
    /* Slots inside a NESTED template belong to the inner host, and are
     * invisible here anyway: they sit in that template's own content
     * fragment, not in this tree. */
    slots = frag.querySelectorAll('slot');
    for (i = 0; i < slots.length; i++) {
      if (slotClaims(slots[i], node)) {
        return slots[i];
      }
    }

    return null;
  }

  /* ---- slotchange ---------------------------------------------------- *
   *
   * One scan per shadow root per macrotask: every mutation that can move
   * the assignment (an insert into the shadow fragment, a light child
   * added to or removed from the host) marks the root, and the deferred
   * pass walks that root's slots, recomputes each one's assigned list,
   * and fires `slotchange` on the ones whose count changed. Deferred so
   * that Lit's `@slotchange` listeners -- attached in the same render
   * commit that inserts the slot -- are in place before the event, and
   * coalesced so a render that inserts a hundred nodes costs one scan.
   *
   * Both halves of that used to be quadratic, and ibm.com -- Carbon/c4d,
   * a masthead of several hundred custom elements -- spent 53.6s of a
   * 301s load in three fires of this one timer (2026-09-05):
   *
   *  - the pending list was de-duplicated with indexOf(), so a render
   *    that marks N roots pays O(N^2) pointer compares BEFORE the scan
   *    starts;
   *  - the scan then re-walked the host's light children once PER SLOT,
   *    and slotClaims() re-read the slot's own `name` attribute once per
   *    child on top of that.
   *
   * So: the pending list is de-duplicated with a stamp on the root, and
   * each root walks its host's children ONCE, bucketing them by the slot
   * name they ask for; every slot then reads its count out of the bucket.
   * O(children + slots) per root instead of O(children x slots). */
  var SLOT_LAST = '__ns_slotchange_seen';
  var SLOT_HOOKED = '__ns_slotchange_hooked';
  /* The root a hooked host or fragment belongs to, so the prototype-level
   * hooks below can find it from a child's parentNode. */
  var SLOT_ROOT = '__ns_slotchange_root';
  var SLOT_QUEUED = '__ns_slotchange_queued';
  var slotScanRoots = [];
  var slotScanArmed = false;

  /* Same nodes, in the same order? `last` is what the slot saw at its
   * previous scan (nothing yet = nothing assigned). */
  function slotSameNodes(last, nodes) {
    var i;

    if (!last) {
      return nodes.length === 0;
    }
    if (last.length !== nodes.length) {
      return false;
    }
    for (i = 0; i < nodes.length; i++) {
      if (last[i] !== nodes[i]) {
        return false;
      }
    }
    return true;
  }

  /* Recompute one root's assignments and fire slotchange where the
   * assigned nodes moved. The lists are a SNAPSHOT taken before any event
   * is dispatched: a listener that mutates the tree re-marks the root
   * through the same hooks that marked it the first time, so the next
   * macrotask still sees the change -- and one busy listener can no
   * longer make every remaining slot re-walk a tree it is still editing.
   *
   * NODES, not a count: reddit's feed swaps its "next page" partial for
   * the one the response carries (`parent.insertBefore(fresh, old);
   * old.remove()`), one assigned element before and one after. A count
   * saw no change there, no slotchange fired, and the feed's load-after
   * controller -- which observes the partials a slotchange hands it --
   * never learned about the new one: the third page never loaded. */
  function slotScanRoot(root) {
    var frag = contentOf(root);
    var hosts = [];
    var slots, slot, host, shadow, child, lists, want, nodes, k, i, j;

    if (!frag || typeof frag.querySelectorAll !== 'function') {
      return;
    }
    /* Slots inside a NESTED template belong to the inner host and sit in
     * that template's own fragment, so this scan does not expect to see
     * them -- but nothing below depends on that holding: the host is
     * resolved per slot and the buckets are keyed by it. */
    slots = frag.querySelectorAll('slot');
    if (slots.length === 0) {
      return;
    }

    for (i = 0; i < slots.length; i++) {
      slot = slots[i];
      host = slotHost(slot);

      /* One bucket of light children per host. Every slot in one
       * fragment normally shares a host, so this lookup is a single
       * compare and the children are walked exactly once per root. */
      lists = null;
      for (j = 0; j < hosts.length; j++) {
        if (hosts[j].host === host) {
          lists = hosts[j].lists;
          break;
        }
      }

      if (lists === null) {
        lists = {};
        shadow = host ? (host[SHADOW] || findShadowTemplate(host)) : null;
        /* Mirrors slotClaims(): an element goes to the slot named by its
         * `slot` attribute, text goes to the default slot, anything else
         * is not assignable. The shadow root is a child of the host like
         * any other and would answer the default slot's claim, so it is
         * skipped by identity exactly as slotAssignedNodes() does it.
         * Keys carry a leading space so a slot called "__proto__" or
         * "constructor" cannot collide with Object.prototype. */
        for (child = host ? host.firstChild : null; child;
             child = child.nextSibling) {
          if (child === shadow) {
            continue;
          }
          if (child.nodeType === 1) {
            want = (typeof child.getAttribute === 'function') ?
                     child.getAttribute('slot') : null;
            want = (want === null || want === undefined) ?
                     '' : String(want);
          } else if (child.nodeType === 3 || child.nodeType === 4) {
            want = '';
          } else {
            continue;
          }
          want = ' ' + want;
          (lists[want] || (lists[want] = [])).push(child);
        }
        hosts.push({ host: host, lists: lists });
      }

      want = ' ' + slotName(slot);
      nodes = lists[want] || [];
      /* slotAssignedNodes() never lets a slot claim itself. A bucket
       * cannot know that, so take it back on the one shape where it can
       * happen: a slot sitting among its own host's light children. */
      if (nodes.length > 0 && slot.parentNode === host) {
        k = nodes.indexOf(slot);
        if (k >= 0) {
          nodes = nodes.slice(0, k).concat(nodes.slice(k + 1));
        }
      }

      if (slotSameNodes(slot[SLOT_LAST], nodes)) {
        continue;
      }
      try { slot[SLOT_LAST] = nodes.slice(); } catch (e) { /* - */ }
      try {
        slot.dispatchEvent(new Event('slotchange', { bubbles: true }));
      } catch (e2) { /* a listener threw; the scan goes on */ }
    }
  }

  function slotScanRun() {
    var roots = slotScanRoots;
    var i;

    slotScanRoots = [];
    slotScanArmed = false;

    /* Unstamped up front rather than one at a time: a listener firing in
     * the scan below may mutate a root still in this list and has to be
     * able to queue it again -- and if a scan throws, no root is left
     * stamped-but-unlisted, which would wedge it out of every future
     * scan. Being scanned twice costs nothing; the SLOT_LAST compare
     * turns the second pass into a no-op. */
    for (i = 0; i < roots.length; i++) {
      try { roots[i][SLOT_QUEUED] = false; } catch (e) { /* - */ }
    }

    for (i = 0; i < roots.length; i++) {
      slotScanRoot(roots[i]);
    }
  }

  function scheduleSlotScan(root) {
    var stamped = false;

    if (!root) {
      return;
    }

    if (root[SLOT_QUEUED] !== true) {
      try {
        root[SLOT_QUEUED] = true;
        stamped = (root[SLOT_QUEUED] === true);
      } catch (e) {
        stamped = false;
      }
      /* A root that refuses the stamp falls back to the linear check, so
       * it is still queued only once. */
      if (stamped || slotScanRoots.indexOf(root) === -1) {
        slotScanRoots.push(root);
      }
    }

    if (!slotScanArmed) {
      slotScanArmed = true;
      setTimeout(slotScanRun, 0);
    }
  }

  /* Shadow the container methods of ONE object (a shadow root's content
   * fragment, or the host element itself) with versions that mark the
   * root for a scan. Own-property shadowing, so only the objects a
   * shadow root actually touches pay; the prototypes stay native. */
  function hookSlotMutations(target, root) {
    var names = ['appendChild', 'insertBefore', 'replaceChild',
                 'removeChild'];
    var i;

    if (!target || target[SLOT_HOOKED]) {
      return;
    }
    try {
      Object.defineProperty(target, SLOT_HOOKED, {
        value: true, configurable: true
      });
    } catch (e) {
      try { target[SLOT_HOOKED] = true; } catch (e2) { return; }
    }
    try {
      Object.defineProperty(target, SLOT_ROOT, {
        value: root, configurable: true
      });
    } catch (e3) {
      try { target[SLOT_ROOT] = root; } catch (e4) { /* - */ }
    }

    for (i = 0; i < names.length; i++) {
      (function (name, orig) {
        if (typeof orig !== 'function') {
          return;
        }
        try {
          Object.defineProperty(target, name, {
            value: function () {
              var out = orig.apply(this, arguments);

              scheduleSlotScan(root);
              return out;
            },
            writable: true, configurable: true
          });
        } catch (e3) {
          /* the native one stays; that mutation path just never fires */
        }
      })(names[i], target[names[i]]);
    }
  }

  /* The root behind a hooked host or fragment, or null. */
  function slotRootOf(node) {
    var root = null;

    if (!node) {
      return null;
    }
    try { root = node[SLOT_ROOT]; } catch (e) { root = null; }
    return root || null;
  }

  /* The mutations the two hooked objects never see: a light child
   * inserted or removed THROUGH ITSELF -- remove(), before(), after(),
   * replaceWith(), insertAdjacent*, outerHTML -- and a host rebuilt with
   * innerHTML. reddit's feed takes its next page out of exactly such a
   * swap (the partial's Replace mode ends with `old.remove()`).
   * Prototype-level, so every call pays one own-property probe on the
   * parent; the wrappers otherwise hand straight through. */
  function hookChildNodeMutations() {
    var protos = [];
    var childNames = ['remove', 'before', 'after', 'replaceWith'];
    var adjNames = ['insertAdjacentHTML', 'insertAdjacentElement',
                    'insertAdjacentText'];
    var i, j;

    function protoOf(ctor) {
      return (typeof ctor === 'function' && ctor.prototype &&
              typeof ctor.prototype === 'object') ? ctor.prototype : null;
    }
    function own(proto, name) {
      return Object.prototype.hasOwnProperty.call(proto, name) &&
             typeof proto[name] === 'function';
    }
    function wrapChild(proto, name) {
      var orig = proto[name];

      defOn(proto, name, function () {
        var parent = this.parentNode;
        var out = orig.apply(this, arguments);
        var root = slotRootOf(parent) || slotRootOf(this.parentNode);

        if (root) {
          scheduleSlotScan(root);
        }
        return out;
      });
    }
    function wrapAdjacent(proto, name) {
      var orig = proto[name];

      defOn(proto, name, function (where) {
        var out = orig.apply(this, arguments);
        var w = String(where).toLowerCase();
        var root = slotRootOf((w === 'beforebegin' || w === 'afterend') ?
                              this.parentNode : this);

        if (root) {
          scheduleSlotScan(root);
        }
        return out;
      });
    }
    function wrapSetter(proto, name, pick) {
      var desc;

      try {
        desc = Object.getOwnPropertyDescriptor(proto, name);
      } catch (e) {
        desc = null;
      }
      if (!desc || typeof desc.set !== 'function' || !desc.configurable) {
        return;
      }
      try {
        Object.defineProperty(proto, name, {
          get: desc.get,
          set: function (v) {
            var target = pick(this);

            desc.set.call(this, v);
            /* pick() read the parent BEFORE the write for outerHTML,
             * which unhooks the element from it. */
            if (target) {
              scheduleSlotScan(target);
            }
          },
          enumerable: desc.enumerable,
          configurable: true
        });
      } catch (e2) { /* the native one stays */ }
    }

    protos.push(protoOf(global.Element));
    protos.push(protoOf(global.CharacterData));
    for (i = 0; i < protos.length; i++) {
      if (!protos[i]) {
        continue;
      }
      for (j = 0; j < childNames.length; j++) {
        if (own(protos[i], childNames[j])) {
          wrapChild(protos[i], childNames[j]);
        }
      }
    }
    if (protos[0]) {
      for (j = 0; j < adjNames.length; j++) {
        if (own(protos[0], adjNames[j])) {
          wrapAdjacent(protos[0], adjNames[j]);
        }
      }
      wrapSetter(protos[0], 'outerHTML', function (el) {
        return slotRootOf(el.parentNode);
      });
      wrapSetter(protos[0], 'innerHTML', function (el) {
        return slotRootOf(el);
      });
    }
  }
  hookChildNodeMutations();

  section(function () {
    /* A <slot> is an HTMLSlotElement now (nsq_node_class() picks
     * the class by tag name; the binding is an empty interface), so
     * the API goes on that prototype. The bound interface object exists
     * before this file runs -- the fallback constructor further down is
     * only made when it does not -- so a function here is the real
     * class. HTMLUnknownElement.prototype stays as the fallback for a
     * build without the binding, which is what this used to be: every
     * unknown element got the methods, guarded on the tag. */
    var proto = (typeof global.HTMLSlotElement === 'function' &&
                 global.HTMLSlotElement.prototype &&
                 typeof global.HTMLSlotElement.prototype === 'object') ?
                  global.HTMLSlotElement.prototype :
                (typeof global.HTMLUnknownElement === 'function') ?
                  global.HTMLUnknownElement.prototype : null;

    if (!proto || typeof proto.assignedNodes === 'function') {
      return;
    }

    /* Guarding on the tag keeps what calling one on a <foo-bar> does
     * what it was: throw a TypeError. */
    function slotOnly(el) {
      if (!isSlot(el)) {
        throw new TypeError(String(el && el.nodeName).toLowerCase() +
                            ' has no slot API');
      }
      return el;
    }

    defOn(proto, 'assignedNodes', function (options) {
      return slotAssignedNodes(slotOnly(this),
                               !!(options && options.flatten), 0);
    });

    defOn(proto, 'assignedElements', function (options) {
      var nodes = slotAssignedNodes(slotOnly(this),
                                    !!(options && options.flatten), 0);
      var out = [];
      var i;

      for (i = 0; i < nodes.length; i++) {
        if (nodes[i].nodeType === 1) {
          out.push(nodes[i]);
        }
      }

      return out;
    });

    try {
      Object.defineProperty(proto, 'name', {
        configurable: true,
        get: function () {
          return isSlot(this) ? slotName(this) : undefined;
        },
        set: function (v) {
          if (isSlot(this)) {
            this.setAttribute('name', String(v));
          }
        }
      });
    } catch (ignored) {
    }
  });

  /* `x instanceof HTMLSlotElement` is how a component decides whether the
   * node it walked to is a slot; with the name missing that is a
   * ReferenceError rather than a false. Same shape as ShadowRoot above. */
  section(function () {
    var SlotCtor;

    if (typeof global.HTMLSlotElement === 'function') {
      return;
    }

    SlotCtor = function HTMLSlotElement() {
      throw new TypeError('Illegal constructor');
    };

    SlotCtor.prototype = Object.create(
      (typeof HTMLElement === 'function' && HTMLElement.prototype) ?
        HTMLElement.prototype : Object.prototype
    );
    defOn(SlotCtor.prototype, 'constructor', SlotCtor);

    if (typeof Symbol === 'function' && Symbol.hasInstance) {
      try {
        Object.defineProperty(SlotCtor, Symbol.hasInstance, {
          value: isSlot, configurable: true
        });
      } catch (ignored) {
      }
    }

    defOn(global, 'HTMLSlotElement', SlotCtor);
  });

  /* element.slot (the attribute a light child names its slot with) and
   * element.assignedSlot (the slot that claimed it). */
  if (Element.prototype.slot === undefined) {
    try {
      Object.defineProperty(Element.prototype, 'slot', {
        configurable: true,
        get: function () {
          var v = this.getAttribute('slot');

          return (v === null || v === undefined) ? '' : String(v);
        },
        set: function (v) {
          this.setAttribute('slot', String(v));
        }
      });
    } catch (ignored) {
    }
  }

  section(function () {
    var protos = [Element.prototype];
    var i;

    if (typeof global.Text === 'function' &&
        global.Text.prototype !== undefined) {
      protos.push(global.Text.prototype);
    }

    for (i = 0; i < protos.length; i++) {
      if (protos[i].assignedSlot !== undefined) {
        continue;
      }
      try {
        Object.defineProperty(protos[i], 'assignedSlot', {
          configurable: true,
          get: function () {
            return assignedSlotOf(this);
          }
        });
      } catch (ignored) {
      }
    }
  });
})
