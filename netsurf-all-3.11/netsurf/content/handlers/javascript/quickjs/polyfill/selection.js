/* ---- getSelection ------------------------------------------------ *
 *
 * The real one, over the core's text selection: what the user has
 * highlighted with the mouse is what a script reads.
 * Window::__nsSelectionInfo hands over the selected text and the DOM
 * nodes the two ends fall in; this turns that into the interface pages
 * expect, including a Range for getRangeAt().
 *
 * `window.getSelection().toString()` is how a page reads what the user
 * highlighted before a copy, and comment/share widgets call it on every
 * mouseup. It used to answer "nothing selected" always, which is a
 * truthful shape but a false answer.
 *
 * A script can also set the selection, and that half is kept here
 * rather than pushed into the core: a Range the page built is remembered
 * and reported back, and its text is stashed where
 * document.execCommand('copy') looks -- which is the entire point of
 * the "select this node then copy" idiom. What it does NOT do is
 * highlight that range on screen; the core selection is driven by byte
 * offsets that a DOM range cannot be mapped onto without re-walking the
 * box tree, and nothing observable to the page depends on it.
 *
 * Not implemented, deliberately: modify(), deleteFromDocument() and the
 * editing half of the API. There is no editing here (see
 * Document::execCommand), so a caret to move or a range to delete does
 * not exist.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, defOn = nsk.defOn;

  var nativeInfo = typeof global.__nsSelectionInfo === 'function' ?
      global.__nsSelectionInfo : null;
  var stashText = typeof global.__nsSetSelectionText === 'function' ?
      global.__nsSetSelectionText : null;
  var paintCaret = typeof global.__nsCaretAt === 'function' ?
      global.__nsCaretAt : null;
  var paintRange = typeof global.__nsSelectRange === 'function' ?
      global.__nsSelectRange : null;
  var trace = typeof global.__nsTrace === 'function' ?
      global.__nsTrace : null;

  function tr(msg) {
    if (trace === null) {
      return;
    }
    try {
      trace.call(global, String(msg));
    } catch (e) { }
  }

  /* Ranges the page put here itself. While this is non-empty it IS the
   * selection, exactly as in a browser: setting a selection from script
   * replaces whatever the user had. */
  var scriptRanges = [];

  /* Which END of scriptRanges[0] the user is holding still.
   *
   * A Range has a start and an end and knows nothing about direction; a
   * Selection has an anchor (fixed) and a focus (moving), and Shift+arrow
   * moves the focus. Reporting the range's START as the anchor is right
   * only while the selection runs forwards -- drag the focus to the LEFT
   * of the anchor and the two swap over, and every further extend() then
   * re-anchors on the end that was supposed to be moving. That is what
   * made Shift+Left on playground.lexical.dev select one character and
   * then nothing: each keypress rebuilt a one-character range from the
   * point it had just moved to.
   *
   * { node, offset }, or null when the anchor is simply the start. */
  var anchorPoint = null;

  /* selectionchange, the event every contenteditable editor syncs on.
   *
   * Without it a click inside an editable region is invisible to the page:
   * the core moves its caret, getSelection() would report the new point --
   * and nothing ever asks. Lexical and every other React editor subscribe
   * to it on the document (React routes it specially, outside its
   * delegated-event table) and read the DOM selection from the handler;
   * with no event their model keeps whatever selection it last wrote,
   * which for a fresh document is the end of it. That is the whole of
   * "typing only ever appends" on playground.lexical.dev.
   *
   * Queued rather than fired inline, as in a browser: it is dispatched
   * once per task however many times the selection moved within it, so a
   * script that walks a Range in a loop does not get a storm, and an
   * editor that sets the selection from inside its own reconcile is not
   * re-entered mid-write. */
  var changePending = false;

  /* Move the drawn caret to wherever the selection now is. A collapsed
   * selection is a caret; anything else has no single point to draw, and
   * a selection outside any editable region has no business showing one,
   * so both take it away. */
  function syncCaret() {
    if (paintCaret === null) {
      return;
    }
    try {
      if (scriptRanges.length > 0) {
        var r = scriptRanges[0];

        if (r.collapsed && isEditable(r.startContainer)) {
          paintCaret.call(global, r.startContainer, r.startOffset);
          highlight(null, 0, null, 0);
        } else {
          paintCaret.call(global, null, 0);
          /* Not collapsed: the reader should SEE it. The DOM range is
           * invisible on its own -- the highlight is the core's own
           * selection, and this is what puts the page's range there. */
          highlight(selection.anchorNode, selection.anchorOffset,
                    selection.focusNode, selection.focusOffset);
        }
      }
      /* No script range: the core placed the caret itself on the click
       * and is already drawing it. Nothing to do -- and nothing to
       * undo, or the click's own caret would be wiped here. */
    } catch (e) { }
  }

  function highlight(an, ao, fn, fo) {
    if (paintRange === null) {
      return;
    }
    try {
      paintRange.call(global, an, ao, fn, fo);
    } catch (e) { }
  }

  function isEditable(node) {
    var n = node;

    while (n) {
      if (n.nodeType === 1) {
        var a = n.getAttribute ? n.getAttribute('contenteditable') : null;

        if (a !== null && a !== undefined) {
          a = String(a).toLowerCase();
          if (a === 'false') {
            return false;
          }
          if (a === '' || a === 'true') {
            return true;
          }
        }
        if (n.tagName === 'TEXTAREA' || n.tagName === 'INPUT') {
          return false;
        }
      }
      n = n.parentNode;
    }
    return false;
  }

  function fireSelectionChange() {
    var d = global.document;
    var ev;

    changePending = false;
    syncCaret();
    if (!d || typeof d.createEvent !== 'function' ||
        typeof d.dispatchEvent !== 'function') {
      return;
    }
    try {
      ev = d.createEvent('Event');
      /* Does not bubble and is not cancelable, per the spec -- listeners
       * go on the document, which is where editors put them. */
      ev.initEvent('selectionchange', false, false);
      d.dispatchEvent(ev);
      /* One line per selection change, budgeted by __nsTrace: this is
       * the whole editable-caret story in a log -- where the page thinks
       * the caret is, and whether that came from the core or from the
       * page's own Range. */
      tr('SELCH ' + selDesc());
    } catch (e) {
      tr('SELCH threw ' + e);
    }
  }

  /* What the selection currently looks like, for a trace line. */
  function selDesc() {
    var n, o;

    try {
      if (scriptRanges.length > 0) {
        n = scriptRanges[0].startContainer;
        o = scriptRanges[0].startOffset;
      } else {
        var info = selInfo();

        if (!info) {
          return 'none';
        }
        n = info.anchorNode;
        o = info.anchorOffset;
      }
      if (!n) {
        return 'null';
      }
      return (n.nodeName || '?') + '@' + o +
             ' parent=' + (n.parentNode ? n.parentNode.nodeName : '-') +
             ' focus=' + selection.focusOffset +
             ' script=' + (scriptRanges.length > 0 ? 1 : 0);
    } catch (e) {
      return 'err ' + e;
    }
  }

  function selectionChanged() {
    /* A script collapsing the selection takes the highlight away NOW,
     * not in the queued fireSelectionChange below.
     *
     * The queue is a task away, and the caller is usually an editor that
     * has just deleted the selected text and is collapsing the selection
     * over the gap. Left until the queue ran, the core kept painting the
     * old byte range -- over whatever text had moved into it -- and the
     * highlight visibly outlived the delete.
     *
     * Only a script range, and only a collapsed one: an empty
     * scriptRanges means the core owns the selection (a mouse drag) and
     * clearing on the way past would wipe it, and a range that is still
     * a range would flicker if cleared and repainted on every
     * Shift+arrow. */
    try {
      if (scriptRanges.length > 0 && scriptRanges[0].collapsed) {
        highlight(null, 0, null, 0);
      }
    } catch (e) { }
    if (changePending) {
      return;
    }
    changePending = true;
    try {
      global.setTimeout(fireSelectionChange, 0);
    } catch (e) {
      changePending = false;
    }
  }

  /* A press by the USER supersedes whatever range a script last set --
   * it does in a browser, and here it has to be said out loud, because
   * selInfo() below stops asking the core the moment scriptRanges is
   * non-empty. Left as it was, one setBaseAndExtent() anywhere on the
   * page made every later click permanently invisible to getSelection().
   *
   * Capturing, so the range is gone before the page's own mousedown
   * handlers run and read the selection. */
  function watchUserSelection() {
    var d = global.document;

    if (!d || typeof d.addEventListener !== 'function') {
      return;
    }
    d.addEventListener('mousedown', function () {
      if (scriptRanges.length > 0) {
        scriptRanges = [];
      }
      /* And the anchor with them: the press is the new anchor, and a
       * leftover one makes the next Shift+arrow extend from wherever
       * the last selection began. */
      anchorPoint = null;
    }, true);
    /* The caret the core placed is settled by the time the button comes
     * back up; that is the moment to tell the page. */
    d.addEventListener('mouseup', function () {
      selectionChanged();
    }, true);
  }

  function selInfo() {
    if (scriptRanges.length > 0 || nativeInfo === null) {
      return null;
    }
    try {
      return nativeInfo.call(global);
    } catch (e) {
      return null;
    }
  }

  function rangeText(r) {
    try {
      return String(r);
    } catch (e) {
      return '';
    }
  }

  /* Tell the clipboard path what a script-made selection holds, so a
   * following execCommand('copy') copies the right thing. */
  function stash(text) {
    if (stashText === null) {
      return;
    }
    try {
      stashText.call(global, text === undefined ? '' : String(text));
    } catch (e) { }
  }

  /* A Range from two points in either order.
   *
   * setEnd() with a point BEFORE the start does not throw -- the spec
   * says it collapses the range onto the new end -- so a backwards
   * selection built the naive way silently comes out empty rather than
   * raising anything to catch. That is what made Shift+Left move the
   * caret one character at a time and select nothing, while Shift+Right
   * worked: only one of the two directions hits the case.
   *
   * So the order is checked afterwards, by whether the start stayed put,
   * and the range is rebuilt the other way round when it did not. */
  function rangeBetween(an, ao, fn, fo) {
    var r;

    if (!global.document ||
        typeof global.document.createRange !== 'function') {
      return null;
    }
    r = global.document.createRange();
    try {
      r.setStart(an, ao);
      r.setEnd(fn, fo);
    } catch (e) {
      return null;
    }
    if (r.startContainer !== an || r.startOffset !== ao) {
      /* setEnd moved the start: the focus is before the anchor. */
      try {
        r.setStart(fn, fo);
        r.setEnd(an, ao);
      } catch (e2) {
        return null;
      }
    }
    return r;
  }

  function Selection() { }

  function selDefine(name, get) {
    try {
      Object.defineProperty(Selection.prototype, name,
                            { get: get, configurable: true });
    } catch (e) { }
  }

  selDefine('rangeCount', function () {
    var info;

    if (scriptRanges.length > 0) {
      return scriptRanges.length;
    }
    info = selInfo();
    return info ? 1 : 0;
  });

  /* True when the recorded anchor is the range's END, i.e. the selection
   * runs backwards. */
  function anchorIsEnd() {
    var r = scriptRanges[0];

    return anchorPoint !== null && r !== undefined &&
           anchorPoint.node === r.endContainer &&
           anchorPoint.offset === r.endOffset &&
           !(anchorPoint.node === r.startContainer &&
             anchorPoint.offset === r.startOffset);
  }

  selDefine('anchorNode', function () {
    var info;

    if (scriptRanges.length > 0) {
      return anchorIsEnd() ? scriptRanges[0].endContainer :
          scriptRanges[0].startContainer;
    }
    info = selInfo();
    return info && info.anchorNode !== undefined ? info.anchorNode : null;
  });

  selDefine('anchorOffset', function () {
    var info;

    if (scriptRanges.length > 0) {
      return anchorIsEnd() ? scriptRanges[0].endOffset :
          scriptRanges[0].startOffset;
    }
    info = selInfo();
    return info && info.anchorOffset !== undefined ? info.anchorOffset : 0;
  });

  selDefine('focusNode', function () {
    var info;

    if (scriptRanges.length > 0) {
      return anchorIsEnd() ? scriptRanges[0].startContainer :
          scriptRanges[0].endContainer;
    }
    info = selInfo();
    return info && info.focusNode !== undefined ? info.focusNode : null;
  });

  selDefine('focusOffset', function () {
    var info;

    if (scriptRanges.length > 0) {
      return anchorIsEnd() ? scriptRanges[0].startOffset :
          scriptRanges[0].endOffset;
    }
    info = selInfo();
    return info && info.focusOffset !== undefined ? info.focusOffset : 0;
  });

  /* Per the spec: the two ends being the same point, not the text
   * between them being empty. Reading it off toString() made a real
   * selection look collapsed whenever the text came back empty, and an
   * editor that asks "is there anything selected?" before deleting then
   * decided there was not. */
  selDefine('isCollapsed', function () {
    return this.anchorNode === this.focusNode &&
           this.anchorOffset === this.focusOffset;
  });

  /* 'None', 'Caret' or 'Range'. A collapsed one is a caret -- which an
   * editable region now really has, placed by the click (see
   * html_content::caret_idx). */
  selDefine('type', function () {
    if (this.rangeCount === 0) {
      return 'None';
    }
    return this.isCollapsed ? 'Caret' : 'Range';
  });

  Selection.prototype.toString = function () {
    var info;

    if (scriptRanges.length > 0) {
      return rangeText(scriptRanges[0]);
    }
    info = selInfo();
    return (info && typeof info.text === 'string') ? info.text : '';
  };

  Selection.prototype.getRangeAt = function (index) {
    var info;
    var r;

    index = Number(index) || 0;
    if (scriptRanges.length > 0) {
      if (index < 0 || index >= scriptRanges.length) {
        throw new RangeError('IndexSizeError: no range at index ' + index);
      }
      return scriptRanges[index];
    }

    info = selInfo();
    if (!info || index !== 0) {
      throw new RangeError('IndexSizeError: no range at index ' + index);
    }

    /* Built fresh each time: the user can move the selection between
     * two reads, and a cached range would go stale silently. */
    if (typeof global.Range !== 'function' || !global.document ||
        typeof global.document.createRange !== 'function') {
      throw new Error('NotSupportedError: no Range implementation');
    }
    r = global.document.createRange();
    if (info.anchorNode) {
      try {
        r.setStart(info.anchorNode, info.anchorOffset || 0);
      } catch (e) { }
    }
    if (info.focusNode) {
      try {
        r.setEnd(info.focusNode, info.focusOffset || 0);
      } catch (e2) { }
    }
    return r;
  };

  /*  anchor names which end the user is holding, for a selection
   * built by extend(); without it the anchor is the range's start. */
  Selection.prototype.addRange = function (range, anchor) {
    if (!range) {
      return;
    }
    scriptRanges = [range];
    anchorPoint = (anchor === undefined) ? null : anchor;
    stash(rangeText(range));
    selectionChanged();
  };

  Selection.prototype.removeRange = function (range) {
    var i = scriptRanges.indexOf(range);

    if (i >= 0) {
      scriptRanges.splice(i, 1);
    }
    stash(scriptRanges.length > 0 ? rangeText(scriptRanges[0]) : '');
  };

  Selection.prototype.removeAllRanges = function () {
    scriptRanges = [];
    anchorPoint = null;
    stash('');
    selectionChanged();
  };

  Selection.prototype.empty = Selection.prototype.removeAllRanges;

  /* The one everything actually calls: select a node's contents, then
   * copy. */
  Selection.prototype.selectAllChildren = function (node) {
    var r;

    if (!node || !global.document ||
        typeof global.document.createRange !== 'function') {
      return;
    }
    r = global.document.createRange();
    try {
      r.selectNodeContents(node);
    } catch (e) {
      return;
    }
    this.addRange(r);
  };

  Selection.prototype.setBaseAndExtent =
      function (anchorNode, anchorOffset, focusNode, focusOffset) {
    var r;

    if (!global.document ||
        typeof global.document.createRange !== 'function') {
      return;
    }
    r = rangeBetween(anchorNode, anchorOffset, focusNode, focusOffset);
    if (r === null) {
      return;
    }
    this.addRange(r, { node: anchorNode, offset: anchorOffset });
  };

  Selection.prototype.collapse = function (node, offset) {
    var r;

    if (node === null) {
      this.removeAllRanges();
      return;
    }
    if (!global.document ||
        typeof global.document.createRange !== 'function') {
      return;
    }
    r = global.document.createRange();
    try {
      r.setStart(node, Number(offset) || 0);
      r.collapse(true);
    } catch (e) {
      return;
    }
    this.addRange(r);
  };

  Selection.prototype.collapseToStart = function () {
    var r;

    if (this.rangeCount === 0) {
      return;
    }
    r = this.getRangeAt(0);
    this.collapse(r.startContainer, r.startOffset);
  };

  Selection.prototype.collapseToEnd = function () {
    var r;

    if (this.rangeCount === 0) {
      return;
    }
    r = this.getRangeAt(0);
    this.collapse(r.endContainer, r.endOffset);
  };

  /* Move the focus end, keeping the anchor where it is -- which is what
   * Shift+arrow does. Anchored on THIS selection's anchor rather than on
   * the current range's start, because the current range may itself be
   * backwards: dragging the focus left of the anchor has to keep the
   * anchor, and setEnd() before the start throws rather than flipping. */
  Selection.prototype.extend = function (node, offset) {
    var anchorNode = this.anchorNode;
    var anchorOffset = this.anchorOffset;
    var off = Number(offset) || 0;
    var r;

    if (anchorNode === null || anchorNode === undefined) {
      this.collapse(node, off);
      return;
    }
    if (!global.document ||
        typeof global.document.createRange !== 'function') {
      return;
    }
    r = rangeBetween(anchorNode, anchorOffset, node, off);
    if (r === null) {
      return;
    }
    this.addRange(r, { node: anchorNode, offset: anchorOffset });
  };

  Selection.prototype.containsNode = function (node, partial) {
    var r;

    if (!node || this.rangeCount === 0) {
      return false;
    }
    r = this.getRangeAt(0);
    if (typeof r.intersectsNode === 'function' && partial) {
      try {
        return r.intersectsNode(node);
      } catch (e) { }
    }
    /* Without a comparison to make, the honest answer is whether the
     * node is one of the two ends. */
    return r.startContainer === node || r.endContainer === node;
  };

  /* Editing is not implemented, so this cannot do what its name says.
   * It is present because callers chain off it. */
  Selection.prototype.deleteFromDocument = function () { };

  /* The element a position is being edited in, or null. */
  function editableHost(node) {
    var n = node;

    while (n) {
      if (n.nodeType === 1) {
        var a = n.getAttribute ? n.getAttribute('contenteditable') : null;

        if (a !== null && a !== undefined) {
          a = String(a).toLowerCase();
          if (a === 'false') {
            return null;
          }
          if (a === '' || a === 'true') {
            return n;
          }
        }
      }
      n = n.parentNode;
    }
    return null;
  }

  /* Every non-empty text node under a root, in document order. */
  function textNodesUnder(root) {
    var out = [];

    (function walk(n) {
      var c;

      for (c = n.firstChild; c; c = c.nextSibling) {
        if (c.nodeType === 3) {
          if (c.data.length > 0) {
            out.push(c);
          }
        } else if (c.nodeType === 1) {
          walk(c);
        }
      }
    })(root);

    return out;
  }

  /* The text under a root as one flat string of positions.
   *
   * A position is an index into the concatenated text, which is the only
   * way to step a character without tripping over the node joins: the end
   * of one text node and the start of the next are the SAME position, so
   * a stepper that moves node-by-node moves nowhere at a join. That is
   * not academic -- it is a Backspace at the edge of a <strong> deleting
   * nothing.
   */
  function posToIndex(nodes, node, offset) {
    var i, idx = 0;

    for (i = 0; i < nodes.length; i++) {
      if (nodes[i] === node) {
        return idx + Math.min(offset, nodes[i].data.length);
      }
      idx += nodes[i].data.length;
    }
    /* Not a text node we know: an element position, which is either
     * before everything or after it. */
    return (offset > 0) ? idx : 0;
  }

  function indexToPos(nodes, idx) {
    var i, len;

    for (i = 0; i < nodes.length; i++) {
      len = nodes[i].data.length;
      /* A position at a join belongs to the node that STARTS there,
       * except at the very end where there is no next node. */
      if (idx < len || i === nodes.length - 1) {
        return { node: nodes[i], offset: Math.min(idx, len) };
      }
      idx -= len;
    }
    return null;
  }

  function totalLength(nodes) {
    var i, n = 0;

    for (i = 0; i < nodes.length; i++) {
      n += nodes[i].data.length;
    }
    return n;
  }

  /* The character at a flat index, or '' past the ends. */
  function charAtIndex(nodes, idx) {
    var i, len;

    if (idx < 0) {
      return '';
    }
    for (i = 0; i < nodes.length; i++) {
      len = nodes[i].data.length;
      if (idx < len) {
        return nodes[i].data.charAt(idx);
      }
      idx -= len;
    }
    return '';
  }

  function isWordChar(ch) {
    return ch !== '' && !/\s/.test(ch);
  }

  /* Selection.modify -- the API an editor uses to ask the BROWSER to move
   * the caret by a character, a word or a line.
   *
   * This was a no-op stub, and that is the whole of "Backspace and Delete
   * do nothing when nothing is selected": Lexical's deleteCharacter()
   * collapses to this. For a collapsed selection it does not delete
   * anything itself -- it calls modify('extend', backward, 'character')
   * to turn the caret into a one-character selection and then removes
   * THAT. With modify doing nothing the selection stayed collapsed and
   * removing it removed nothing. Shift+arrow worked only because the
   * selection was already a range by the time Backspace arrived.
   */
  Selection.prototype.modify = function (alter, direction, granularity) {
    var node = this.focusNode;
    var offset = this.focusOffset;
    var forward, host, nodes, at, next, rect, target, p;

    if (node === null || node === undefined) {
      return;
    }
    alter = String(alter === undefined ? 'move' : alter).toLowerCase();
    direction = String(direction === undefined ?
                       'forward' : direction).toLowerCase();
    granularity = String(granularity === undefined ?
                         'character' : granularity).toLowerCase();
    /* left/right are the visual pair; with no RTL support they are the
     * logical ones. */
    forward = (direction === 'forward' || direction === 'right');

    host = editableHost(node);
    if (host === null) {
      host = global.document ? global.document.body : null;
    }
    if (host === null) {
      return;
    }

    if (granularity === 'character' || granularity === 'word') {
      nodes = textNodesUnder(host);
      at = posToIndex(nodes, node, offset);
      next = totalLength(nodes);

      if (forward ? (at >= next) : (at <= 0)) {
        return;
      }
      at += forward ? 1 : -1;

      if (granularity === 'word') {
        /* Over the whitespace, then over the word: where a word-wise
         * caret lands in a browser. The character a further step would
         * pass over is the one at `at` going forward, and the one just
         * before it going back. */
        while (at > 0 && at < next &&
               !isWordChar(charAtIndex(nodes, forward ? at : at - 1))) {
          at += forward ? 1 : -1;
        }
        while (at > 0 && at < next &&
               isWordChar(charAtIndex(nodes, forward ? at : at - 1))) {
          at += forward ? 1 : -1;
        }
      }
      p = indexToPos(nodes, at);
      if (p === null) {
        return;
      }
    } else if (granularity === 'lineboundary' || granularity === 'line' ||
               granularity === 'linebreak') {
      /* Geometry: there are no lines in the DOM, only boxes. */
      if (typeof global.__nsCaretRect !== 'function' ||
          typeof global.__nsPosAtPoint !== 'function') {
        return;
      }
      try {
        rect = global.__nsCaretRect.call(global, node, offset);
      } catch (e) {
        return;
      }
      if (!rect) {
        return;
      }
      if (granularity === 'line') {
        /* One line up or down, keeping the column. */
        target = [rect[0], forward ?
                  rect[1] + rect[2] + Math.max(1, Math.round(rect[2] / 2)) :
                  rect[1] - Math.max(1, Math.round(rect[2] / 2))];
      } else {
        /* Far off the end of this line; the nearest-text search clamps
         * to the last box on it. */
        target = [forward ? 1000000 : -1000000,
                  rect[1] + Math.round(rect[2] / 2)];
      }
      try {
        p = global.__nsPosAtPoint.call(global, host, target[0], target[1]);
      } catch (e2) {
        return;
      }
      if (!p) {
        return;
      }
      p = { node: p[0], offset: p[1] };
    } else {
      /* documentboundary, sentence, paragraph: not implemented, and
       * doing half of one is worse than saying no. */
      return;
    }

    if (alter === 'extend') {
      this.extend(p.node, p.offset);
    } else {
      this.collapse(p.node, p.offset);
    }
  };

  var selection = new Selection();

  watchUserSelection();

  def('Selection', Selection);
  def('getSelection', function () { return selection; });

  /* On the PROTOTYPE, not just on our own document: an iframe's
   * contentDocument is a separate Document object in this same heap, and
   * patching the instance left it without the method. rrweb (the session
   * recorder rozetka.com.ua bundles) walks into every frame it sees on
   * load and calls doc.getSelection() there -- which threw
   * "Document.getSelection is not a function" and took its whole
   * attachIframe path down with it. Now that iframe load events fire for
   * real, that path runs on every page carrying a recorder. */
  if (global.Document && global.Document.prototype) {
    defOn(global.Document.prototype, 'getSelection', function () {
      return selection;
    });
  }
  if (global.document && typeof global.document.getSelection !== 'function') {
    defOn(global.document, 'getSelection', function () {
      return selection;
    });
  }
})
