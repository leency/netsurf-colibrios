/* ---- ParentNode.append/prepend/replaceChildren -------------------- *
 *
 * append() and prepend() are native on Element and Document, but nothing
 * has replaceChildren() and DocumentFragment has none of the three. The
 * gap is not theoretical: <relative-time> (Gitea's timestamps, and the
 * same element GitHub ships) does `root.replaceChildren(span)` in its
 * CONSTRUCTOR, so a missing method aborts the upgrade and every date on
 * the page stays unformatted. */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn;

  /* "(Node or DOMString)..." -- a string becomes a Text node in the
   * node's own document, which is what the native append() does too. */
  function toNode(owner, item) {
    if (item !== null && item !== undefined && item.nodeType !== undefined) {
      return item;
    }
    var doc = owner.ownerDocument || owner;
    return doc.createTextNode(String(item));
  }

  function jsAppend() {
    for (var i = 0; i < arguments.length; i++) {
      this.appendChild(toNode(this, arguments[i]));
    }
  }

  function jsPrepend() {
    var first = this.firstChild;
    for (var i = 0; i < arguments.length; i++) {
      this.insertBefore(toNode(this, arguments[i]), first);
    }
  }

  function replaceChildren() {
    while (this.firstChild) {
      this.removeChild(this.firstChild);
    }
    /* Prefer the native append: it handles the argument conversion in C
     * and is the one path both branches should share. */
    var append = typeof this.append === 'function' ? this.append : jsAppend;
    append.apply(this, arguments);
  }

  var protos = [
    typeof Element === 'function' ? Element.prototype : null,
    typeof Document === 'function' ? Document.prototype : null,
    typeof DocumentFragment === 'function' ?
      DocumentFragment.prototype : null,
    typeof ShadowRoot === 'function' ? ShadowRoot.prototype : null
  ];

  for (var i = 0; i < protos.length; i++) {
    if (!protos[i]) {
      continue;
    }
    if (typeof protos[i].append !== 'function') {
      defOn(protos[i], 'append', jsAppend);
    }
    if (typeof protos[i].prepend !== 'function') {
      defOn(protos[i], 'prepend', jsPrepend);
    }
    if (typeof protos[i].replaceChildren !== 'function') {
      defOn(protos[i], 'replaceChildren', replaceChildren);
    }
  }
})
