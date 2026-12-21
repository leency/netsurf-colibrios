/* ---- DOM Traversal and DOM Range ---------------------------------- *
 *
 * NodeIterator, TreeWalker and Range are absent from the bindings (the
 * IDL stubs return undefined), so document.createNodeIterator() and
 * friends handed back nothing and every consumer fell over on the first
 * property access. All three are implemented here in JS over the native
 * node tree, following the WHATWG DOM algorithms, including the live
 * adjustments: NodeIterator pre-removing steps and Range boundary fixups
 * ride on libdom's synchronous DOMNodeRemoved/DOMNodeInserted mutation
 * events, which fire before/after the tree change respectively.
 *
 * Scope note: mutations inside subtrees that are not attached to their
 * document don't bubble to the document node, so live objects pointing
 * into detached trees miss adjustments. Nothing observable depends on
 * that today.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, defOn = nsk.defOn, describe = nsk.describe,
      warn = nsk.warn;

  if (typeof Document !== 'function' || !Document.prototype) {
    return;
  }

  /* -- DOMException-shaped errors ---------------------------------- */
  var EXC = {
    INDEX_SIZE_ERR: 1, DOMSTRING_SIZE_ERR: 2, HIERARCHY_REQUEST_ERR: 3,
    WRONG_DOCUMENT_ERR: 4, INVALID_CHARACTER_ERR: 5, NO_DATA_ALLOWED_ERR: 6,
    NO_MODIFICATION_ALLOWED_ERR: 7, NOT_FOUND_ERR: 8, NOT_SUPPORTED_ERR: 9,
    INUSE_ATTRIBUTE_ERR: 10, INVALID_STATE_ERR: 11, SYNTAX_ERR: 12,
    INVALID_MODIFICATION_ERR: 13, NAMESPACE_ERR: 14, INVALID_ACCESS_ERR: 15,
    VALIDATION_ERR: 16, TYPE_MISMATCH_ERR: 17, SECURITY_ERR: 18,
    NETWORK_ERR: 19, ABORT_ERR: 20, URL_MISMATCH_ERR: 21,
    QUOTA_EXCEEDED_ERR: 22, TIMEOUT_ERR: 23, INVALID_NODE_TYPE_ERR: 24,
    DATA_CLONE_ERR: 25
  };

  function domError(code, name, message) {
    var e = new Error(message || name);
    e.name = name;
    e.code = code;
    for (var k in EXC) {
      e[k] = EXC[k];
    }
    return e;
  }

  /* -- tree order helpers ------------------------------------------ */
  function nodeLength(node) {
    var t = node.nodeType;
    if (t === 3 || t === 4 || t === 8 || t === 7) {
      return node.data ? node.data.length : 0;
    }
    return node.childNodes.length;
  }

  function nodeIndex(node) {
    var i = 0;
    var n = node.previousSibling;
    while (n) {
      i += 1;
      n = n.previousSibling;
    }
    return i;
  }

  /* nodeIndex() deferred until something actually wants it.
   *
   * Both mutation hooks need the mutated node's index -- but only for a
   * range whose boundary container IS the node's parent, or which the
   * node encloses. Neither is true of the overwhelming majority of
   * mutations, so the walk was being done and thrown away every time.
   * Hoisting it out of the per-range loop was not enough: it is the walk
   * itself that costs, and CodeMirror mutates the DOM many times per
   * keystroke. Computed on demand and cached for the one mutation, it
   * disappears from the profile.
   */
  function lazyIndex(node) {
    return { node: node, value: -1 };
  }

  function idxOf(li) {
    if (li.value < 0) {
      li.value = nodeIndex(li.node);
    }
    return li.value;
  }

  function isInclusiveAncestor(a, b) {
    while (b) {
      if (b === a) {
        return true;
      }
      b = b.parentNode;
    }
    return false;
  }

  function rootOf(node) {
    while (node.parentNode) {
      node = node.parentNode;
    }
    return node;
  }

  function deepLast(node) {
    while (node.lastChild) {
      node = node.lastChild;
    }
    return node;
  }

  /* Next node in tree order confined to root's subtree.
   *
   * __nsFollowing does the whole step in C when it is there. The JS
   * version below costs two to four binding crossings per node, and a
   * full-document walk -- which is what an LCP probe does -- was 29% of
   * this page's JS time. */
  var nativeFollowing = (typeof global.__nsFollowing === 'function') ?
      global.__nsFollowing : null;

  function following(node, root) {
    if (nativeFollowing) {
      return nativeFollowing(node, root || null);
    }
    if (node.firstChild) {
      return node.firstChild;
    }
    var n = node;
    while (n) {
      if (n === root) {
        return null;
      }
      if (n.nextSibling) {
        return n.nextSibling;
      }
      n = n.parentNode;
    }
    return null;
  }

  /* Next node in tree order that is outside node's own subtree. */
  function followingOutside(node, root) {
    var n = node;
    while (n) {
      if (n === root) {
        return null;
      }
      if (n.nextSibling) {
        return n.nextSibling;
      }
      n = n.parentNode;
    }
    return null;
  }

  function preceding(node, root) {
    if (node === root) {
      return null;
    }
    var p = node.previousSibling;
    if (p) {
      return deepLast(p);
    }
    return node.parentNode;
  }

  /* -1 / 0 / 1: a before / same as / after b, in tree order. Both must
   * share a root; callers guarantee that. */
  function cmpTreeOrder(a, b) {
    if (a === b) {
      return 0;
    }
    var pa = [];
    var pb = [];
    var n;
    for (n = a; n; n = n.parentNode) {
      pa.unshift(n);
    }
    for (n = b; n; n = n.parentNode) {
      pb.unshift(n);
    }
    var i = 0;
    while (i < pa.length && i < pb.length && pa[i] === pb[i]) {
      i += 1;
    }
    if (i === pa.length) {
      return -1; /* a is an ancestor of b */
    }
    if (i === pb.length) {
      return 1;
    }
    return nodeIndex(pa[i]) < nodeIndex(pb[i]) ? -1 : 1;
  }

  /* Position of boundary point (nodeA, offA) relative to (nodeB, offB):
   * -1 before, 0 equal, 1 after. WHATWG DOM 5.2. */
  function bpPosition(nodeA, offA, nodeB, offB) {
    if (nodeA === nodeB) {
      return offA < offB ? -1 : (offA > offB ? 1 : 0);
    }
    if (cmpTreeOrder(nodeA, nodeB) > 0) {
      return -bpPosition(nodeB, offB, nodeA, offA);
    }
    if (isInclusiveAncestor(nodeA, nodeB)) {
      var child = nodeB;
      while (child.parentNode !== nodeA) {
        child = child.parentNode;
      }
      return nodeIndex(child) < offA ? 1 : -1;
    }
    return -1;
  }

  /* -- per-document live object registry --------------------------- *
   * One pair of mutation listeners per document keeps every live Range
   * and in-flight NodeIterator honest. Registration is lazy: a document
   * gets its hooks the first time a range or iterator is created for
   * it. */
  var registries = new WeakMap();

  /* The registry must not keep what it watches alive.
   *
   * Every live Range has to follow the tree, so it goes in this list and
   * stays reachable from it -- which means it can never be collected, and
   * a page that makes ranges in a loop makes the mutation hooks slower
   * for ever. CodeMirror measures a character by building a range over
   * it, so that loop is "one per keystroke, several per redraw": by the
   * time the profile was taken the two hooks were 71 of 75 JS samples.
   *
   * Held weakly, a range the page has dropped falls out at the next GC
   * and liveEach() compacts it away as it passes. Without WeakRef the
   * behaviour is exactly what it was.
   */
  var hasWeakRef = (typeof global.WeakRef === 'function');

  /* `hasWeakRef` is settled once, when this file runs, and that turned out
   * not to be the same thing as WeakRef being there when it is USED: a
   * session on beautifier.io threw 224 TypeErrors out of the push below,
   * every one of them `undefined is not a function`. Whatever removes it,
   * a registry that throws takes its CALLER down with it -- and one of
   * those callers is the Range constructor, so `document.createRange()`
   * starts throwing and every measurement on the page stops.
   *
   * So test at the point of use, and let the two halves disagree: an entry
   * says for itself whether it is a WeakRef, which keeps a list written
   * before the disappearance readable after it. */
  function liveTrack(list, obj) {
    if (hasWeakRef && typeof global.WeakRef === 'function') {
      try {
        list.push(new global.WeakRef(obj));
        return;
      } catch (e) {
        /* fall through to the strong reference */
      }
    }
    list.push(obj);
  }

  function liveEach(list, fn) {
    var kept = 0;
    var i, entry, obj;

    for (i = 0; i < list.length; i++) {
      entry = list[i];
      obj = (entry !== null && entry !== undefined &&
             typeof entry.deref === 'function') ? entry.deref() : entry;
      if (obj === undefined) {
        continue;
      }
      list[kept++] = entry;
      fn(obj);
    }
    list.length = kept;
  }

  function registryFor(doc) {
    var reg = registries.get(doc);
    if (reg) {
      return reg;
    }
    reg = { ranges: [], iterators: [] };
    registries.set(doc, reg);
    try {
      doc.addEventListener('DOMNodeRemoved', function (ev) {
        var removed = ev.target;
        var index;

        liveEach(reg.iterators, function (it) {
          it._nodeRemoved(removed);
        });
        if (reg.ranges.length === 0) {
          return;
        }
        index = lazyIndex(removed);
        liveEach(reg.ranges, function (r) {
          r._nodeRemoved(removed, index);
        });
      }, false);
      doc.addEventListener('DOMNodeInserted', function (ev) {
        var node = ev.target;
        var parent = node.parentNode;
        var index;

        /* Nothing is watching: skip the sibling walk entirely. This is
         * the common case on a page that never made a range, and it is
         * on the path of every single node insertion. */
        if (!parent || reg.ranges.length === 0) {
          return;
        }
        index = lazyIndex(node);
        liveEach(reg.ranges, function (r) {
          r._nodeInserted(parent, index);
        });
      }, false);
    } catch (e) {
      warn('traversal registry hooks: ' + describe(e));
    }
    return reg;
  }

  /* -- NodeFilter --------------------------------------------------- */
  var NodeFilterConst = {
    FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3,
    SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 0x1, SHOW_ATTRIBUTE: 0x2,
    SHOW_TEXT: 0x4, SHOW_CDATA_SECTION: 0x8, SHOW_ENTITY_REFERENCE: 0x10,
    SHOW_ENTITY: 0x20, SHOW_PROCESSING_INSTRUCTION: 0x40,
    SHOW_COMMENT: 0x80, SHOW_DOCUMENT: 0x100, SHOW_DOCUMENT_TYPE: 0x200,
    SHOW_DOCUMENT_FRAGMENT: 0x400, SHOW_NOTATION: 0x800
  };
  if (typeof global.NodeFilter === 'undefined') {
    def('NodeFilter', NodeFilterConst);
  }

  /* Filter a node within a traverser (WHATWG DOM 6.1). Exceptions from
   * the callback propagate to the caller with the traverser state
   * untouched. */
  function applyFilter(t, node) {
    if (t._active) {
      throw domError(11, 'InvalidStateError',
                     'recursive traversal filter use');
    }
    if (!(((t.whatToShow >>> (node.nodeType - 1)) & 1))) {
      return 3;
    }
    var f = t.filter;
    if (f === null || f === undefined) {
      return 1;
    }
    t._active = true;
    var result;
    try {
      result = (typeof f === 'function') ? f(node) : f.acceptNode(node);
    } finally {
      t._active = false;
    }
    return Number(result);
  }

  /* -- NodeIterator -------------------------------------------------- */
  function NodeIterator(root, whatToShow, filter) {
    this.root = root;
    this.whatToShow = whatToShow >>> 0;
    this.filter = filter || null;
    this._active = false;
    /* Reference pointer, and the in-flight traversal candidate. Both
     * get the spec's pre-removing adjustment; keeping the candidate as
     * live state is what lets a filter callback remove nodes under the
     * traversal's feet (Acid3 tests 2 and 3). */
    this._ref = { node: root, before: true };
    this._cand = { node: root, before: true };
    this._candActive = false;
    var doc = root.ownerDocument || root;
    var reg = registryFor(doc);
    liveTrack(reg.iterators, this);
  }

  NodeIterator.prototype = {
    get referenceNode() { return this._ref.node; },
    get pointerBeforeReferenceNode() { return this._ref.before; },

    detach: function () { /* no-op per spec */ },

    /* WHATWG DOM pre-removing steps, applied to one pointer. */
    _adjust: function (ptr, removed) {
      if (removed === this.root ||
          !isInclusiveAncestor(removed, ptr.node)) {
        return;
      }
      if (ptr.before) {
        var next = followingOutside(removed, this.root);
        if (next) {
          ptr.node = next;
          return;
        }
        ptr.before = false;
      }
      var prev = removed.previousSibling;
      ptr.node = prev ? deepLast(prev) : removed.parentNode;
    },

    _nodeRemoved: function (removed) {
      this._adjust(this._ref, removed);
      if (this._candActive) {
        this._adjust(this._cand, removed);
      }
    },

    _traverse: function (forward) {
      this._cand.node = this._ref.node;
      this._cand.before = this._ref.before;
      this._candActive = true;
      try {
        while (true) {
          if (forward) {
            if (!this._cand.before) {
              var n = following(this._cand.node, this.root);
              if (!n) {
                return null;
              }
              this._cand.node = n;
            } else {
              this._cand.before = false;
            }
          } else {
            if (this._cand.before) {
              var p = preceding(this._cand.node, this.root);
              if (!p) {
                return null;
              }
              this._cand.node = p;
            } else {
              this._cand.before = true;
            }
          }
          var target = this._cand.node;
          if (applyFilter(this, target) === 1) {
            this._ref.node = this._cand.node;
            this._ref.before = this._cand.before;
            return target;
          }
        }
      } finally {
        this._candActive = false;
      }
    },

    nextNode: function () { return this._traverse(true); },
    previousNode: function () { return this._traverse(false); }
  };

  /* -- TreeWalker ---------------------------------------------------- */
  function TreeWalker(root, whatToShow, filter) {
    this.root = root;
    this.whatToShow = whatToShow >>> 0;
    this.filter = filter || null;
    this._active = false;
    this.currentNode = root;
  }

  TreeWalker.prototype = {
    parentNode: function () {
      var node = this.currentNode;
      while (node && node !== this.root) {
        node = node.parentNode;
        if (node && applyFilter(this, node) === 1) {
          this.currentNode = node;
          return node;
        }
      }
      return null;
    },

    _children: function (first) {
      var node = first ? this.currentNode.firstChild
                       : this.currentNode.lastChild;
      while (node) {
        var result = applyFilter(this, node);
        if (result === 1) {
          this.currentNode = node;
          return node;
        }
        if (result === 3) {
          var child = first ? node.firstChild : node.lastChild;
          if (child) {
            node = child;
            continue;
          }
        }
        while (node) {
          var sib = first ? node.nextSibling : node.previousSibling;
          if (sib) {
            node = sib;
            break;
          }
          var parent = node.parentNode;
          if (!parent || parent === this.root ||
              parent === this.currentNode) {
            return null;
          }
          node = parent;
        }
      }
      return null;
    },

    firstChild: function () { return this._children(true); },
    lastChild: function () { return this._children(false); },

    _siblings: function (next) {
      var node = this.currentNode;
      if (node === this.root) {
        return null;
      }
      while (true) {
        var sibling = next ? node.nextSibling : node.previousSibling;
        while (sibling) {
          node = sibling;
          var result = applyFilter(this, node);
          if (result === 1) {
            this.currentNode = node;
            return node;
          }
          sibling = next ? node.firstChild : node.lastChild;
          if (result === 2 || !sibling) {
            sibling = next ? node.nextSibling : node.previousSibling;
          }
        }
        node = node.parentNode;
        if (!node || node === this.root) {
          return null;
        }
        if (applyFilter(this, node) === 1) {
          return null;
        }
      }
    },

    nextSibling: function () { return this._siblings(true); },
    previousSibling: function () { return this._siblings(false); },

    previousNode: function () {
      var node = this.currentNode;
      while (node !== this.root) {
        var sibling = node.previousSibling;
        while (sibling) {
          node = sibling;
          var result = applyFilter(this, node);
          while (result !== 2 && node.lastChild) {
            node = node.lastChild;
            result = applyFilter(this, node);
          }
          if (result === 1) {
            this.currentNode = node;
            return node;
          }
          sibling = node.previousSibling;
        }
        if (node === this.root || !node.parentNode) {
          return null;
        }
        node = node.parentNode;
        if (applyFilter(this, node) === 1) {
          this.currentNode = node;
          return node;
        }
      }
      return null;
    },

    nextNode: function () {
      var node = this.currentNode;
      var result = 1;
      while (true) {
        while (result !== 2 && node.firstChild) {
          node = node.firstChild;
          result = applyFilter(this, node);
          if (result === 1) {
            this.currentNode = node;
            return node;
          }
        }
        var sibling = null;
        var temp = node;
        while (temp) {
          if (temp === this.root) {
            return null;
          }
          sibling = temp.nextSibling;
          if (sibling) {
            node = sibling;
            break;
          }
          temp = temp.parentNode;
        }
        if (!temp) {
          return null;
        }
        result = applyFilter(this, node);
        if (result === 1) {
          this.currentNode = node;
          return node;
        }
      }
    }
  };

  defOn(Document.prototype, 'createNodeIterator',
        function (root, whatToShow, filter /* , entityRefs */) {
    if (!root || root.nodeType === undefined) {
      throw new TypeError('createNodeIterator wants a Node root');
    }
    return new NodeIterator(root,
                            whatToShow === undefined ? 0xFFFFFFFF
                                                     : whatToShow,
                            filter);
  });

  defOn(Document.prototype, 'createTreeWalker',
        function (root, whatToShow, filter /* , entityRefs */) {
    if (!root || root.nodeType === undefined) {
      throw new TypeError('createTreeWalker wants a Node root');
    }
    return new TreeWalker(root,
                          whatToShow === undefined ? 0xFFFFFFFF
                                                   : whatToShow,
                          filter);
  });

  /* NodeIterator and TreeWalker, as globals.
   *
   * Both were reachable only through the factory methods above: the
   * interface names themselves did not exist, so vimeo.com's player
   * bundle -- which writes `TreeWalker` directly, to subclass-check what
   * a helper handed it -- died on "ReferenceError: TreeWalker is not
   * defined" and took the rest of its module with it.
   *
   * Published unconditionally, for the reason spelled out at Range
   * below: createTreeWalker() returns one of the objects above, so the
   * constructor a script sees has to be the one those came from, or
   * `instanceof` is false against the very objects the document just
   * made. Neither interface is constructible in any browser -- the IDL
   * gives them no constructor and `new TreeWalker()` is "Illegal
   * constructor" -- so what goes on the window is a throwing function
   * carrying the prototype and the NodeFilter constants the IDL mirrors
   * onto both.
   */
  function publishTraverser(name, Ctor, proto) {
    Ctor.prototype = proto;
    proto.constructor = Ctor;
    for (var k in NodeFilterConst) {
      if (Object.prototype.hasOwnProperty.call(NodeFilterConst, k)) {
        Ctor[k] = NodeFilterConst[k];
      }
    }
    def(name, Ctor);
  }

  /* Named function expressions: the inner binding shadows the outer
   * implementation only inside its own body, and it is what an error
   * message about the constructor will quote. */
  publishTraverser('NodeIterator', function NodeIterator() {
    throw new TypeError('Illegal constructor');
  }, NodeIterator.prototype);

  publishTraverser('TreeWalker', function TreeWalker() {
    throw new TypeError('Illegal constructor');
  }, TreeWalker.prototype);

  /* -- Range --------------------------------------------------------- */

  function isCharData(node) {
    var t = node.nodeType;
    return t === 3 || t === 4 || t === 8 || t === 7;
  }

  /* WHATWG DOM 4.2.3 pre-insertion validity, the parts a Range needs.
   * libdom does not police the document-node child constraints itself,
   * so surroundContents()/insertNode() enforce them here. */
  function ensurePreInsertValidity(node, parent, child) {
    var pt = parent.nodeType;
    if (pt !== 1 && pt !== 9 && pt !== 11) {
      throw domError(3, 'HierarchyRequestError',
                     'parent cannot hold children');
    }
    if (isInclusiveAncestor(node, parent)) {
      throw domError(3, 'HierarchyRequestError',
                     'node is an inclusive ancestor of parent');
    }
    if (child && child.parentNode !== parent) {
      throw domError(8, 'NotFoundError', 'child is not in parent');
    }
    var nt = node.nodeType;
    if (nt !== 1 && nt !== 3 && nt !== 4 && nt !== 7 && nt !== 8 &&
        nt !== 10 && nt !== 11) {
      throw domError(3, 'HierarchyRequestError', 'invalid node kind');
    }
    if ((nt === 3 && pt === 9) || (nt === 10 && pt !== 9)) {
      throw domError(3, 'HierarchyRequestError',
                     'text in document / doctype outside document');
    }
    if (pt === 9) {
      var eltCount = 0;
      var i;
      var kids = parent.childNodes;
      if (nt === 1) {
        for (i = 0; i < kids.length; i++) {
          if (kids[i].nodeType === 1) {
            throw domError(3, 'HierarchyRequestError',
                           'document already has a root element');
          }
        }
      } else if (nt === 11) {
        for (i = 0; i < node.childNodes.length; i++) {
          if (node.childNodes[i].nodeType === 1) {
            eltCount += 1;
          } else if (node.childNodes[i].nodeType === 3) {
            throw domError(3, 'HierarchyRequestError',
                           'text in document');
          }
        }
        if (eltCount > 1) {
          throw domError(3, 'HierarchyRequestError',
                         'fragment has several root elements');
        }
        if (eltCount === 1) {
          for (i = 0; i < kids.length; i++) {
            if (kids[i].nodeType === 1) {
              throw domError(3, 'HierarchyRequestError',
                             'document already has a root element');
            }
          }
        }
      }
    }
  }

  /* Split a Text node, with the spec's live-range fixups. The insertion
   * listener bumps boundaries past the insertion point; the == index+1
   * case is handled here because the generic rule cannot see it. */
  function splitTextNode(node, offset, reg) {
    var data = node.data;
    var newNode = node.cloneNode(false);
    newNode.data = data.substring(offset);
    var parent = node.parentNode;
    var affected = [];
    if (parent && reg) {
      var idx = nodeIndex(node);
      /* Snapshot before the tree changes underneath us. */
      liveEach(reg.ranges, function (r) {
        affected.push({
          r: r,
          sIn: r._s.node === node && r._s.off > offset,
          eIn: r._e.node === node && r._e.off > offset,
          sAt: r._s.node === parent && r._s.off === idx + 1,
          eAt: r._e.node === parent && r._e.off === idx + 1
        });
      });
    }
    node.data = data.substring(0, offset);
    if (parent) {
      parent.insertBefore(newNode, node.nextSibling);
      for (var j = 0; j < affected.length; j++) {
        var a = affected[j];
        if (a.sIn) {
          a.r._s.node = newNode;
          a.r._s.off -= offset;
        }
        if (a.eIn) {
          a.r._e.node = newNode;
          a.r._e.off -= offset;
        }
        if (a.sAt) {
          a.r._s.off += 1;
        }
        if (a.eAt) {
          a.r._e.off += 1;
        }
      }
    }
    return newNode;
  }

  function Range(doc) {
    this._doc = doc;
    this._s = { node: doc, off: 0 };
    this._e = { node: doc, off: 0 };
    var reg = registryFor(doc);
    liveTrack(reg.ranges, this);
    this._reg = reg;
  }

  /* A node is contained in the range when it lies strictly between the
   * boundary points; partially contained when it is an inclusive
   * ancestor of exactly one of them. */
  function rangeContains(range, node) {
    if (rootOf(node) !== rootOf(range._s.node)) {
      return false;
    }
    var parent = node.parentNode;
    if (!parent) {
      return false;
    }
    var idx = nodeIndex(node);
    return bpPosition(range._s.node, range._s.off, parent, idx) <= 0 &&
           bpPosition(range._e.node, range._e.off, parent, idx + 1) >= 0;
  }

  function partiallyContains(range, node) {
    var a = isInclusiveAncestor(node, range._s.node);
    var b = isInclusiveAncestor(node, range._e.node);
    return (a && !b) || (b && !a);
  }

  function cloneCharSub(node, from, to) {
    var clone = node.cloneNode(false);
    clone.data = node.data.substring(from, to);
    return clone;
  }

  function deleteCharRange(node, from, to) {
    var data = node.data;
    node.data = data.substring(0, from) + data.substring(to);
  }

  /* Shared by cloneContents (cloneOnly) and extractContents. WHATWG
   * DOM 5.5, "extract" / "clone the contents of" a range. */
  function extractOrClone(range, cloneOnly) {
    var doc = range._s.node.ownerDocument || range._s.node;
    var frag = doc.createDocumentFragment();
    if (range.collapsed) {
      return frag;
    }
    var sN = range._s.node;
    var sO = range._s.off;
    var eN = range._e.node;
    var eO = range._e.off;

    if (sN === eN && isCharData(sN)) {
      frag.appendChild(cloneCharSub(sN, sO, eO));
      if (!cloneOnly) {
        deleteCharRange(sN, sO, eO);
      }
      return frag;
    }

    var commonAncestor = sN;
    while (!isInclusiveAncestor(commonAncestor, eN)) {
      commonAncestor = commonAncestor.parentNode;
    }

    var firstPartial = null;
    if (!isInclusiveAncestor(sN, eN)) {
      firstPartial = commonAncestor.firstChild;
      while (firstPartial && !isInclusiveAncestor(firstPartial, sN)) {
        firstPartial = firstPartial.nextSibling;
      }
    }
    var lastPartial = null;
    if (!isInclusiveAncestor(eN, sN)) {
      lastPartial = commonAncestor.firstChild;
      while (lastPartial && !isInclusiveAncestor(lastPartial, eN)) {
        lastPartial = lastPartial.nextSibling;
      }
    }

    var contained = [];
    var kid = commonAncestor.firstChild;
    while (kid) {
      if (rangeContains(range, kid)) {
        contained.push(kid);
      }
      kid = kid.nextSibling;
    }

    /* New boundary for the extraction case. */
    var newNode;
    var newOffset;
    if (isInclusiveAncestor(sN, eN)) {
      newNode = sN;
      newOffset = sO;
    } else {
      var ref = sN;
      while (ref.parentNode && !isInclusiveAncestor(ref.parentNode, eN)) {
        ref = ref.parentNode;
      }
      newNode = ref.parentNode;
      newOffset = nodeIndex(ref) + 1;
    }

    if (firstPartial && isCharData(firstPartial)) {
      frag.appendChild(cloneCharSub(sN, sO, nodeLength(sN)));
      if (!cloneOnly) {
        deleteCharRange(sN, sO, nodeLength(sN));
      }
    } else if (firstPartial) {
      var cloneF = firstPartial.cloneNode(false);
      frag.appendChild(cloneF);
      var subS = new Range(range._doc);
      subS._s.node = sN;
      subS._s.off = sO;
      subS._e.node = firstPartial;
      subS._e.off = nodeLength(firstPartial);
      cloneF.appendChild(extractOrClone(subS, cloneOnly));
    }

    for (var c = 0; c < contained.length; c++) {
      if (cloneOnly) {
        frag.appendChild(contained[c].cloneNode(true));
      } else {
        frag.appendChild(contained[c]);
      }
    }

    if (lastPartial && isCharData(lastPartial)) {
      frag.appendChild(cloneCharSub(eN, 0, eO));
      if (!cloneOnly) {
        deleteCharRange(eN, 0, eO);
      }
    } else if (lastPartial) {
      var cloneL = lastPartial.cloneNode(false);
      frag.appendChild(cloneL);
      var subE = new Range(range._doc);
      subE._s.node = lastPartial;
      subE._s.off = 0;
      subE._e.node = eN;
      subE._e.off = eO;
      cloneL.appendChild(extractOrClone(subE, cloneOnly));
    }

    if (!cloneOnly) {
      range._s.node = newNode;
      range._s.off = newOffset;
      range._e.node = newNode;
      range._e.off = newOffset;
    }
    return frag;
  }

  /* The native createRange(), captured before this section replaces it.
   *
   * The two Ranges are complementary and neither can be dropped. This one
   * has the live boundary fixups -- a range whose contents are removed or
   * inserted around has to follow the tree, and that rides on the mutation
   * events, which are only reachable from JS. The native one is the only
   * one that can MEASURE, because a character position is a question about
   * the box tree.
   *
   * So geometry is delegated: a native range is built on demand over the
   * same boundary points and asked. CodeMirror sizes a character exactly
   * this way -- a range over one character of a scratch node, then its
   * rect -- and with the polyfill shadowing the binding, beautifier.io got
   * "Object.getBoundingClientRect is not a function" (the "Object" being
   * this prototype literal) before the editor drew a line.
   */
  var nativeCreateRange =
    typeof Document.prototype.createRange === 'function' ?
      Document.prototype.createRange : null;

  function nativeRangeFor(range) {
    var nr;

    if (!nativeCreateRange) {
      return null;
    }

    try {
      nr = nativeCreateRange.call(range._doc);
    } catch (e) {
      return null;
    }

    if (!nr || typeof nr.getBoundingClientRect !== 'function') {
      return null;
    }

    try {
      nr.setStart(range._s.node, range._s.off);
      nr.setEnd(range._e.node, range._e.off);
    } catch (e) {
      return null;
    }

    return nr;
  }

  function emptyRect() {
    if (typeof global.DOMRect === 'function') {
      return new global.DOMRect(0, 0, 0, 0);
    }
    return {
      x: 0, y: 0, width: 0, height: 0,
      left: 0, top: 0, right: 0, bottom: 0
    };
  }

  Range.prototype = {
    START_TO_START: 0, START_TO_END: 1, END_TO_END: 2, END_TO_START: 3,

    /* An object-literal prototype has Object as its constructor, which is
     * what every "X is not a function" message about a range used to name.
     * Say Range instead; `r.constructor === Range` is also how some code
     * checks what it was handed. */
    constructor: Range,

    getClientRects: function () {
      var nr = nativeRangeFor(this);
      return nr ? nr.getClientRects() : [];
    },

    getBoundingClientRect: function () {
      var nr = nativeRangeFor(this);
      return nr ? nr.getBoundingClientRect() : emptyRect();
    },

    /* Delegated for the same reason geometry is, and it is the same trap:
     * this prototype shadows the binding, so every method the binding has
     * and this object does not simply stops existing. Parsing markup "as
     * if" it were written at this position needs the context element's
     * content model and insertion mode, which only the HTML parser behind
     * Range::createContextualFragment knows.
     *
     * A native range over the same boundary points parses into the right
     * document without being told which: the binding takes the document
     * from the start container's ownerDocument, so a fragment built for a
     * document.implementation.createHTMLDocument() scratch document
     * belongs to that document and can be appended to its body.
     *
     * Google's SafeHtml sanitiser is the caller that made this visible.
     * `um.prototype.oe` builds a scratch document, selects its body, and
     * calls this; every sanitised string threw "TypeError: undefined is
     * not a function" instead. On support.google.com/search each result
     * title goes through it, so the whole results list came out as one
     * empty card.
     */
    createContextualFragment: function (html) {
      var nr = nativeRangeFor(this);
      var ctx, frag, doc;

      if (nr && typeof nr.createContextualFragment === 'function') {
        return nr.createContextualFragment(String(html));
      }

      /* No binding to delegate to. Parse in a stand-in for the context
       * element, which is right everywhere the content model does not
       * depend on the parent (so: not inside a table). */
      doc = this._doc || global.document;
      ctx = this._s.node;
      while (ctx && ctx.nodeType !== 1) {
        ctx = ctx.parentNode;
      }
      ctx = ctx && ctx.cloneNode ? ctx.cloneNode(false) :
        doc.createElement('div');
      ctx.innerHTML = String(html);

      frag = doc.createDocumentFragment();
      while (ctx.firstChild) {
        frag.appendChild(ctx.firstChild);
      }
      return frag;
    },

    get startContainer() { return this._s.node; },
    get startOffset() { return this._s.off; },
    get endContainer() { return this._e.node; },
    get endOffset() { return this._e.off; },
    get collapsed() {
      return this._s.node === this._e.node && this._s.off === this._e.off;
    },
    get commonAncestorContainer() {
      var n = this._s.node;
      while (n && !isInclusiveAncestor(n, this._e.node)) {
        n = n.parentNode;
      }
      return n;
    },

    _root: function () { return rootOf(this._s.node); },

    _setBoundary: function (isStart, node, offset) {
      if (node.nodeType === 10) {
        throw domError(24, 'InvalidNodeTypeError',
                       'doctype cannot be a boundary container');
      }
      offset = offset >>> 0;
      if (offset > nodeLength(node)) {
        throw domError(1, 'IndexSizeError', 'offset out of bounds');
      }
      var sameRoot = rootOf(node) === this._root();
      if (isStart) {
        this._s.node = node;
        this._s.off = offset;
        if (!sameRoot ||
            bpPosition(this._s.node, this._s.off,
                       this._e.node, this._e.off) > 0) {
          this._e.node = node;
          this._e.off = offset;
        }
      } else {
        this._e.node = node;
        this._e.off = offset;
        if (!sameRoot ||
            bpPosition(this._e.node, this._e.off,
                       this._s.node, this._s.off) < 0) {
          this._s.node = node;
          this._s.off = offset;
        }
      }
    },

    setStart: function (node, offset) {
      this._setBoundary(true, node, offset);
    },
    setEnd: function (node, offset) {
      this._setBoundary(false, node, offset);
    },

    _beforeAfter: function (isStart, node, after) {
      var parent = node.parentNode;
      if (!parent) {
        throw domError(24, 'InvalidNodeTypeError', 'node has no parent');
      }
      this._setBoundary(isStart, parent, nodeIndex(node) + (after ? 1 : 0));
    },

    setStartBefore: function (node) { this._beforeAfter(true, node, false); },
    setStartAfter: function (node) { this._beforeAfter(true, node, true); },
    setEndBefore: function (node) { this._beforeAfter(false, node, false); },
    setEndAfter: function (node) { this._beforeAfter(false, node, true); },

    collapse: function (toStart) {
      if (toStart) {
        this._e.node = this._s.node;
        this._e.off = this._s.off;
      } else {
        this._s.node = this._e.node;
        this._s.off = this._e.off;
      }
    },

    selectNode: function (node) {
      var parent = node.parentNode;
      if (!parent) {
        throw domError(24, 'InvalidNodeTypeError', 'node has no parent');
      }
      var idx = nodeIndex(node);
      this._s.node = parent;
      this._s.off = idx;
      this._e.node = parent;
      this._e.off = idx + 1;
    },

    selectNodeContents: function (node) {
      if (node.nodeType === 10) {
        throw domError(24, 'InvalidNodeTypeError',
                       'cannot select doctype contents');
      }
      this._s.node = node;
      this._s.off = 0;
      this._e.node = node;
      this._e.off = nodeLength(node);
    },

    compareBoundaryPoints: function (how, source) {
      var tp;
      var op;
      if (how === 0) {
        tp = this._s; op = source._s;
      } else if (how === 1) {
        tp = this._e; op = source._s;
      } else if (how === 2) {
        tp = this._e; op = source._e;
      } else if (how === 3) {
        tp = this._s; op = source._e;
      } else {
        throw domError(9, 'NotSupportedError', 'bad how');
      }
      if (this._root() !== rootOf(op.node)) {
        throw domError(4, 'WrongDocumentError', 'ranges in different trees');
      }
      return bpPosition(tp.node, tp.off, op.node, op.off);
    },

    deleteContents: function () {
      extractOrClone(this, false);
    },
    extractContents: function () {
      return extractOrClone(this, false);
    },
    cloneContents: function () {
      return extractOrClone(this, true);
    },

    insertNode: function (node) {
      var sN = this._s.node;
      var sO = this._s.off;
      var t = sN.nodeType;
      if (t === 7 || t === 8 || (t === 3 && !sN.parentNode) ||
          node === sN) {
        throw domError(3, 'HierarchyRequestError',
                       'cannot insert at this boundary');
      }
      var refNode = null;
      if (t === 3) {
        refNode = sN;
      } else {
        refNode = sN.childNodes[sO] || null;
      }
      var parent = refNode ? refNode.parentNode : sN;
      ensurePreInsertValidity(node, parent, refNode);
      if (t === 3) {
        refNode = splitTextNode(sN, sO, this._reg);
      }
      if (node === refNode) {
        refNode = refNode.nextSibling;
      }
      if (node.parentNode) {
        node.parentNode.removeChild(node);
      }
      var newOffset = refNode ? nodeIndex(refNode) : nodeLength(parent);
      newOffset += node.nodeType === 11 ? nodeLength(node) : 1;
      var wasCollapsed = this.collapsed;
      parent.insertBefore(node, refNode);
      if (wasCollapsed) {
        this._e.node = parent;
        this._e.off = newOffset;
      }
    },

    surroundContents: function (newParent) {
      var walkRoot = this.commonAncestorContainer;
      var self = this;
      /* A non-Text node partially contained in the range blocks the
       * operation. */
      var n = walkRoot;
      while (n) {
        if (n.nodeType !== 3 && partiallyContains(self, n)) {
          throw domError(11, 'InvalidStateError',
                         'range splits a non-Text node');
        }
        n = following(n, walkRoot);
      }
      var pt = newParent.nodeType;
      if (pt === 9 || pt === 10 || pt === 11) {
        throw domError(24, 'InvalidNodeTypeError',
                       'bad surroundContents parent');
      }
      var frag = this.extractContents();
      while (newParent.firstChild) {
        newParent.removeChild(newParent.firstChild);
      }
      this.insertNode(newParent);
      newParent.appendChild(frag);
      this.selectNode(newParent);
    },

    cloneRange: function () {
      var r = new Range(this._doc);
      r._s.node = this._s.node;
      r._s.off = this._s.off;
      r._e.node = this._e.node;
      r._e.off = this._e.off;
      return r;
    },

    detach: function () { /* no-op per spec */ },

    isPointInRange: function (node, offset) {
      if (rootOf(node) !== this._root()) {
        return false;
      }
      if (node.nodeType === 10) {
        throw domError(24, 'InvalidNodeTypeError', 'doctype point');
      }
      if (offset > nodeLength(node)) {
        throw domError(1, 'IndexSizeError', 'offset out of bounds');
      }
      return bpPosition(node, offset, this._s.node, this._s.off) >= 0 &&
             bpPosition(node, offset, this._e.node, this._e.off) <= 0;
    },

    comparePoint: function (node, offset) {
      if (rootOf(node) !== this._root()) {
        throw domError(4, 'WrongDocumentError', 'point in another tree');
      }
      if (node.nodeType === 10) {
        throw domError(24, 'InvalidNodeTypeError', 'doctype point');
      }
      if (offset > nodeLength(node)) {
        throw domError(1, 'IndexSizeError', 'offset out of bounds');
      }
      if (bpPosition(node, offset, this._s.node, this._s.off) < 0) {
        return -1;
      }
      if (bpPosition(node, offset, this._e.node, this._e.off) > 0) {
        return 1;
      }
      return 0;
    },

    intersectsNode: function (node) {
      if (rootOf(node) !== this._root()) {
        return false;
      }
      var parent = node.parentNode;
      if (!parent) {
        return true;
      }
      var idx = nodeIndex(node);
      return bpPosition(parent, idx, this._e.node, this._e.off) < 0 &&
             bpPosition(parent, idx + 1, this._s.node, this._s.off) > 0;
    },

    toString: function () {
      var sN = this._s.node;
      var sO = this._s.off;
      var eN = this._e.node;
      var eO = this._e.off;
      if (sN === eN && sN.nodeType === 3) {
        return sN.data.substring(sO, eO);
      }
      var s = '';
      if (sN.nodeType === 3) {
        s += sN.data.substring(sO);
      }
      var root = this.commonAncestorContainer;
      var n = root;
      while (n) {
        if (n.nodeType === 3 && n !== sN && n !== eN &&
            rangeContains(this, n)) {
          s += n.data;
        }
        n = following(n, root);
      }
      if (eN.nodeType === 3) {
        s += eN.data.substring(0, eO);
      }
      return s;
    },

    /* WHATWG DOM "removing steps" for live ranges. Runs off the
     * DOMNodeRemoved event, i.e. before the node detaches. */
    _nodeRemoved: function (removed, li) {
      var parent = removed.parentNode;
      if (!parent) {
        return;
      }
      /* `li` is the mutation's shared lazy index: one holder per removal,
       * resolved by the first range that turns out to care and reused by
       * the rest. Most ranges care about neither branch below and never
       * touch it. */
      if (li === undefined) {
        li = lazyIndex(removed);
      }
      var b;
      var bs = [this._s, this._e];
      for (var i = 0; i < 2; i++) {
        b = bs[i];
        if (isInclusiveAncestor(removed, b.node)) {
          b.node = parent;
          b.off = idxOf(li);
        } else if (b.node === parent && b.off > idxOf(li)) {
          b.off -= 1;
        }
      }
    },

    /* The insert algorithm's live-range step, off DOMNodeInserted. */
    _nodeInserted: function (parent, li) {
      var bs = [this._s, this._e];
      for (var i = 0; i < 2; i++) {
        /* Container first: the index is only worth computing for a range
         * whose boundary sits in the very node being inserted into. */
        if (bs[i].node === parent && bs[i].off > idxOf(li)) {
          bs[i].off += 1;
        }
      }
    }
  };

  defOn(Document.prototype, 'createRange', function () {
    return new Range(this);
  });

  /* Published unconditionally, not "if absent". There IS a native Range
   * global -- it is a real binding now, and it is what the geometry above
   * delegates to -- but createRange() hands back one of these, so leaving
   * the native constructor on the window made `document.createRange()
   * instanceof Range` false. One of the two has to be the one script sees,
   * and it has to be the one script is given. */
  var RangeImpl = Range;
  /* Named, so that "<recv>.<meth> is not a function" says Range and not
   * whatever the variable happened to be called. The inner binding shadows
   * the outer one, hence the alias. */
  var RangeCtor = function Range() {
    return new RangeImpl(global.document);
  };
  RangeCtor.prototype = Range.prototype;
  Range.prototype.constructor = RangeCtor;
  RangeCtor.START_TO_START = 0;
  RangeCtor.START_TO_END = 1;
  RangeCtor.END_TO_END = 2;
  RangeCtor.END_TO_START = 3;
  def('Range', RangeCtor);
})
