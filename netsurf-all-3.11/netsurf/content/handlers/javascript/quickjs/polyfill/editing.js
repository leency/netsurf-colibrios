/* ---- editing: contenteditable typing, copy, cut and paste --------- *
 *
 * The default actions a key press has inside an editable region. They are
 * the browser's job and were simply absent: a character key arriving at a
 * contenteditable element did nothing at all, and Ctrl+C / Ctrl+X /
 * Ctrl+V fired no clipboard event for the page to answer.
 *
 * That is what a CodeMirror 6 editor is made of. It reads its document
 * back out of the DOM: a keystroke is inserted natively into the
 * contenteditable, its MutationObserver sees the character data change,
 * and the editor turns that into an edit of its own state, which it then
 * re-renders. Nothing typed into codemirror.net appeared because that
 * first native insertion never happened (2026-09-03). Copy and paste are
 * the same story from the other end: the editor puts its text on the
 * `copy` event's clipboardData and reads a paste back off the `paste`
 * event, so with no event fired there was nothing to copy and nothing to
 * paste -- the highlight on screen is the editor's own drawing, which the
 * core selection knows nothing about, so the core's Ctrl+C copied "".
 *
 * The one keydown listener below is the default-action handler. It sits on
 * the document, so it runs after every listener the page has bound and can
 * honour a preventDefault() the way a browser does, and it does nothing at
 * all unless the key is a Ctrl clipboard shortcut or the focus is in an
 * editable region.
 *
 * What it does NOT do: rich-text editing (bold, lists, splitting blocks),
 * IME composition, or deletion across an element boundary. Enter,
 * Backspace at the start of a line and the rest of that family are left to
 * the page, which every real editor binds itself.
 */
(function (global, nsk) {
  "use strict";
  var nsShared = nsk.nsShared;

  var doc = global.document;
  /* The document seen here is not the page's: by the time a page runs,
   * `document` is another object and listeners added to this one never
   * fire (Ctrl+C in Monaco copied the core's textarea text). Listen on
   * the window and read the live document at call time. */
  function D() { return global.document || doc; }
  var readClipboard = typeof global.__nsClipboardText === 'function' ?
      global.__nsClipboardText : null;

  if (!doc || typeof doc.addEventListener !== 'function' ||
      typeof doc.createEvent !== 'function') {
    return;
  }

  /* An event of `type` carrying properties its IDL does not declare.
   * Same route the SecurityPolicyViolationEvent shim takes: `new Event()`
   * cannot be given extra fields, createEvent() + defineProperty can. */
  function makeEvent(type, cancelable, fields) {
    var ev = D().createEvent('Event');
    var key;

    ev.initEvent(type, true, !!cancelable);
    for (key in fields) {
      if (!Object.prototype.hasOwnProperty.call(fields, key)) {
        continue;
      }
      try {
        Object.defineProperty(ev, key, {
          value: fields[key], writable: true,
          enumerable: true, configurable: true
        });
      } catch (e) { }
    }
    return ev;
  }

  /* The half of DataTransfer a clipboard event uses. */
  function clipboardData(initial) {
    var store = {};

    function norm(type) {
      var t = String(type === undefined || type === null ? '' : type)
          .toLowerCase();

      return (t === '' || t === 'text') ? 'text/plain' : t;
    }

    if (typeof initial === 'string' && initial !== '') {
      store['text/plain'] = initial;
    }

    return {
      dropEffect: 'none',
      effectAllowed: 'uninitialized',
      files: [],
      /* Monaco's paste reads the text off items, not getData(). */
      get items() {
        return Object.keys(store).map(function (t) {
          var v = store[t];

          return {
            kind: 'string', type: t,
            getAsString: function (cb) {
              if (typeof cb === 'function') {
                setTimeout(function () { cb(v); }, 0);
              }
            },
            getAsFile: function () { return null; }
          };
        });
      },
      get types() { return Object.keys(store); },
      getData: function (type) {
        var v = store[norm(type)];

        return v === undefined ? '' : v;
      },
      setData: function (type, value) {
        store[norm(type)] = String(value);
      },
      clearData: function (type) {
        if (type === undefined) {
          store = {};
        } else {
          delete store[norm(type)];
        }
      },
      setDragImage: function () { }
    };
  }

  /* The editable element holding the focus, or null. A form control has
   * its own editor in the core and must not be touched from here. */
  function editableTarget() {
    var el = D().activeElement;
    var tag;

    if (!el || el.nodeType !== 1) {
      return null;
    }
    tag = el.tagName;
    if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT') {
      return null;
    }
    return el.isContentEditable ? el : null;
  }

  function currentRange() {
    var sel;

    try {
      sel = global.getSelection();
    } catch (e) {
      return null;
    }
    if (!sel || sel.rangeCount === 0) {
      return null;
    }
    try {
      return sel.getRangeAt(0);
    } catch (e2) {
      return null;
    }
  }

  function setCaret(node, offset) {
    try {
      global.getSelection().collapse(node, offset);
    } catch (e) { }
  }

  function inside(host, node) {
    var n = node;

    while (n) {
      if (n === host) {
        return true;
      }
      n = n.parentNode;
    }
    return false;
  }

  /* Where the next character goes: { node, offset }, or null.
   *
   * Normally the caret, which for a scripted editor is the DOM selection
   * it wrote itself. There is no core caret for a contenteditable region
   * -- clicking one starts a text SELECTION, and a click that selects
   * nothing leaves nothing behind -- so when the page has not placed a
   * selection the end of the region is the only honest guess. That is
   * right for the empty box everything starts as, and for typing into a
   * region that has never been clicked. */
  function insertionPoint(host) {
    var r = currentRange();
    var node;

    if (r !== null && inside(host, r.startContainer)) {
      if (!r.collapsed) {
        try {
          r.deleteContents();
        } catch (e) {
          try {
            r.collapse(true);
          } catch (e2) {
            return null;
          }
        }
      }
      return { node: r.startContainer, offset: r.startOffset };
    }

    node = host;
    while (node.lastChild) {
      node = node.lastChild;
    }
    if (node.nodeType === 3) {
      return { node: node, offset: node.data.length };
    }
    if (node.nodeType !== 1) {
      return null;
    }
    return { node: node, offset: node.childNodes.length };
  }

  function insertTextAt(host, text) {
    var at = insertionPoint(host);
    var node, offset, prev, tn;

    if (at === null) {
      return false;
    }
    node = at.node;
    offset = at.offset;

    try {
      if (node.nodeType === 3) {
        node.insertData(offset, text);
        setCaret(node, offset + text.length);
        return true;
      }
      prev = (offset > 0) ? node.childNodes[offset - 1] : null;
      if (prev && prev.nodeType === 3) {
        offset = prev.data.length;
        prev.insertData(offset, text);
        setCaret(prev, offset + text.length);
        return true;
      }
      tn = D().createTextNode(text);
      node.insertBefore(tn, node.childNodes[offset] || null);
      setCaret(tn, text.length);
      return true;
    } catch (e) {
      return false;
    }
  }

  /* ---- caret navigation ------------------------------------------ *
   *
   * Arrow keys, Home and End inside an editable region. This is the
   * browser's job, not the page's: every rich-text editor -- Lexical
   * included -- dispatches its own command for an arrow key, returns
   * false, and lets the browser move the DOM selection, then picks the
   * new position up from the selectionchange that follows. With nothing
   * moving the selection, Shift+arrow selected nothing and a plain arrow
   * did not move the caret at all.
   *
   * Left and Right walk the region's text nodes and need no help. Up,
   * Down, Home and End are geometry -- which text is nearest a point --
   * and the geometry is in the box tree, so they go through
   * __nsCaretRect and __nsPosAtPoint. Both work in document
   * coordinates, so a position round-trips unchanged.
   */
  var posAtPoint = typeof global.__nsPosAtPoint === 'function' ?
      global.__nsPosAtPoint : null;
  var caretRect = typeof global.__nsCaretRect === 'function' ?
      global.__nsCaretRect : null;

  /* Every non-empty text node under the host, in document order. */
  function textNodesIn(host) {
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
    })(host);

    return out;
  }

  /* One character left or right, crossing into the neighbouring text
   * node at either end. Returns null at the edges of the region. */
  function stepChar(host, node, offset, forward) {
    var nodes = textNodesIn(host);
    var i, n;

    if (node.nodeType !== 3) {
      /* An element position: the caret is between children, so start
       * from the text node that side of the boundary. */
      n = nodes.length > 0 ? nodes[forward ? 0 : nodes.length - 1] : null;
      if (n === null) {
        return null;
      }
      return { node: n, offset: forward ? 0 : n.data.length };
    }

    i = nodes.indexOf(node);
    if (i < 0) {
      return null;
    }

    if (forward) {
      if (offset < node.data.length) {
        return { node: node, offset: offset + 1 };
      }
      return (i + 1 < nodes.length) ?
          { node: nodes[i + 1], offset: 0 } : null;
    }
    if (offset > 0) {
      return { node: node, offset: offset - 1 };
    }
    return (i > 0) ?
        { node: nodes[i - 1], offset: nodes[i - 1].data.length } : null;
  }

  function samePlace(a, b) {
    return a !== null && b !== null &&
           a[0] === b[0] && a[1] === b[1];
  }

  function rectAt(node, offset) {
    if (caretRect === null) {
      return null;
    }
    try {
      return caretRect.call(global, node, offset);
    } catch (e) {
      return null;
    }
  }

  /* Where the caret is now, as a DOM position inside the host. */
  function focusPoint(host) {
    var sel, n, o;

    try {
      sel = global.getSelection();
    } catch (e) {
      return null;
    }
    if (!sel) {
      return null;
    }
    n = sel.focusNode;
    o = sel.focusOffset;
    if (!n || !inside(host, n)) {
      return null;
    }
    return { node: n, offset: o };
  }

  function applyPoint(at, extend) {
    try {
      if (extend) {
        global.getSelection().extend(at.node, at.offset);
      } else {
        global.getSelection().collapse(at.node, at.offset);
      }
      return true;
    } catch (e) {
      return false;
    }
  }

  function moveCaret(host, key, extend) {
    var from = focusPoint(host);
    var horizontal = (key === 'ArrowLeft' || key === 'ArrowRight');
    var at, r, target, p, guard, before;

    if (from === null) {
      return false;
    }

    if (horizontal) {
      at = stepChar(host, from.node, from.offset,
                    key === 'ArrowRight');
      if (at === null) {
        return false;
      }
      /* Crossing from the end of one text node to the start of the next
       * lands on the SAME place on screen when the two are inline
       * neighbours -- one keypress would appear to do nothing. Step
       * again while that is true, but never more than a few times: a
       * run of empty inline wrappers should not hang the key. */
      before = rectAt(from.node, from.offset);
      for (guard = 0; guard < 4; guard++) {
        if (!samePlace(before, rectAt(at.node, at.offset))) {
          break;
        }
        p = stepChar(host, at.node, at.offset, key === 'ArrowRight');
        if (p === null) {
          break;
        }
        at = p;
      }
      return applyPoint(at, extend);
    }

    /* Vertical, and the line ends: all four are "which text is nearest
     * this point". */
    if (posAtPoint === null) {
      return false;
    }
    r = rectAt(from.node, from.offset);
    if (r === null) {
      return false;
    }

    if (key === 'ArrowUp') {
      target = [r[0], r[1] - Math.max(1, Math.round(r[2] / 2))];
    } else if (key === 'ArrowDown') {
      target = [r[0], r[1] + r[2] + Math.max(1, Math.round(r[2] / 2))];
    } else if (key === 'Home') {
      /* Far off the left of the line: the nearest-text search clamps,
       * so this lands at the start of the leftmost box on it. */
      target = [-1000000, r[1] + Math.round(r[2] / 2)];
    } else {
      target = [1000000, r[1] + Math.round(r[2] / 2)];
    }

    try {
      p = posAtPoint.call(global, host, target[0], target[1]);
    } catch (e) {
      return false;
    }
    if (!p) {
      return false;
    }
    return applyPoint({ node: p[0], offset: p[1] }, extend);
  }

  /* Backspace / Delete, within one text node. Crossing a node boundary
   * means merging or removing elements -- the rich-text editing this does
   * not do -- so the key is left unhandled there and an editor that binds
   * it does the work itself. */
  function deleteCharAt(host, forward) {
    var r = currentRange();
    var node, offset;

    if (r === null || !inside(host, r.startContainer)) {
      return false;
    }
    if (!r.collapsed) {
      try {
        r.deleteContents();
      } catch (e) {
        return false;
      }
      setCaret(r.startContainer, r.startOffset);
      return true;
    }

    node = r.startContainer;
    offset = r.startOffset;
    if (node.nodeType !== 3) {
      return false;
    }
    try {
      if (!forward && offset > 0) {
        node.deleteData(offset - 1, 1);
        setCaret(node, offset - 1);
        return true;
      }
      if (forward && offset < node.data.length) {
        node.deleteData(offset, 1);
        setCaret(node, offset);
        return true;
      }
    } catch (e2) { }
    return false;
  }

  /* beforeinput and input as the InputEvent they are in Firefox. Editors
   * choose how to take text by looking at `new InputEvent(...)` and its
   * prototype (see the InputEvent section), so the events they are then
   * handed must be the same kind. makeEvent() is the fallback for a realm
   * where the constructor did not install. */
  function inputEvent(type, cancelable, inputType, data) {
    var d = data === undefined ? null : data;

    if (nsShared.InputEvent) {
      try {
        return new nsShared.InputEvent(type, {
          bubbles: true, cancelable: cancelable, composed: true,
          inputType: inputType, data: d, isComposing: false
        });
      } catch (e) { }
    }
    return makeEvent(type, cancelable, {
      inputType: inputType,
      data: d,
      dataTransfer: null,
      isComposing: false,
      getTargetRanges: function () { return []; }
    });
  }

  /* beforeinput is cancelable and comes first; input reports what
   * happened afterwards, and is the one every framework listens for. */
  function fireBeforeInput(host, inputType, data) {
    var ev = inputEvent('beforeinput', true, inputType, data);

    try {
      return host.dispatchEvent(ev) !== false;
    } catch (e) {
      return true;
    }
  }

  function fireInput(host, inputType, data) {
    var ev = inputEvent('input', false, inputType, data);

    try {
      host.dispatchEvent(ev);
    } catch (e) { }
  }

  function edit(host, inputType, data, act) {
    if (!fireBeforeInput(host, inputType, data)) {
      /* Cancelled: handled, with nothing left to do. */
      return true;
    }
    if (!act()) {
      return false;
    }
    fireInput(host, inputType, data);
    return true;
  }

  /* Fire copy/cut/paste at whatever holds the focus. True when the page
   * answered it -- a preventDefault() is how a handler says the clipboard
   * is its business rather than ours. */
  function fireClipboard(type, data) {
    var target = D().activeElement;
    var ev;

    if (!target || target.nodeType !== 1) {
      target = D().body;
    }
    if (!target) {
      return false;
    }
    ev = makeEvent(type, true, { clipboardData: data });
    try {
      return target.dispatchEvent(ev) === false;
    } catch (e) {
      return false;
    }
  }

  function onCopy(cut) {
    var data = clipboardData();
    var text;

    if (!fireClipboard(cut ? 'cut' : 'copy', data)) {
      /* Nobody claimed it: leave the key to the core, which copies the
       * page selection -- the right answer for ordinary text. */
      return false;
    }
    text = data.getData('text/plain');
    if (text !== '') {
      try {
        D().execCommand('copy', false, text);
      } catch (e) { }
    }
    return true;
  }

  function onPaste() {
    var text = '';
    var host;

    if (readClipboard !== null) {
      try {
        text = String(readClipboard.call(global));
      } catch (e) { }
    }
    if (fireClipboard('paste', clipboardData(text))) {
      return true;
    }

    host = editableTarget();
    if (host === null || text === '') {
      return false;
    }
    return edit(host, 'insertFromPaste', text, function () {
      return insertTextAt(host, text);
    });
  }

  /* execCommand('copy'/'cut') fires the event first, like a browser:
   * Monaco's context-menu Copy/Cut is exactly that call, and its text
   * only exists on the `copy` event's clipboardData. The native command
   * alone copied the stale stash, and Cut deleted nothing. */
  var docProto = global.Document && global.Document.prototype;

  if (docProto && typeof docProto.execCommand === 'function') {
    var nativeExec = docProto.execCommand;
    var execBusy = false;

    docProto.execCommand = function (cmd) {
      var c = String(cmd).toLowerCase();

      if ((c === 'copy' || c === 'cut') && !execBusy &&
          typeof arguments[2] !== 'string') {
        execBusy = true;
        try {
          if (onCopy(c === 'cut')) {
            return true;
          }
        } finally {
          execBusy = false;
        }
      }
      return nativeExec.apply(this, arguments);
    };
  }

  global.addEventListener('keydown', function (e) {
    var host, key, forward;

    if (e.defaultPrevented) {
      return;
    }
    key = e.key;
    if (typeof key !== 'string' || key === '') {
      return;
    }

    if (e.ctrlKey || e.metaKey) {
      var handled = false;

      if (e.altKey) {
        return;
      }
      switch (key.toLowerCase()) {
      case 'c':
        handled = onCopy(false);
        break;
      case 'x':
        handled = onCopy(true);
        break;
      case 'v':
        handled = onPaste();
        break;
      default:
        return;
      }
      if (handled) {
        e.preventDefault();
      }
      return;
    }
    if (e.altKey) {
      return;
    }

    host = editableTarget();
    if (host === null) {
      return;
    }

    if (key.length === 1) {
      if (edit(host, 'insertText', key, function () {
        return insertTextAt(host, key);
      })) {
        e.preventDefault();
      }
      return;
    }

    if (key === 'ArrowLeft' || key === 'ArrowRight' ||
        key === 'ArrowUp' || key === 'ArrowDown' ||
        key === 'Home' || key === 'End') {
      if (moveCaret(host, key, e.shiftKey)) {
        e.preventDefault();
      }
      return;
    }

    if (key === 'Backspace' || key === 'Delete') {
      forward = (key === 'Delete');
      if (edit(host, forward ? 'deleteContentForward' :
               'deleteContentBackward', undefined, function () {
        return deleteCharAt(host, forward);
      })) {
        e.preventDefault();
      }
    }
  }, false);

  /* A click moves the caret, and the caret it moves is the core's -- but
   * a selection the page (or the last keystroke here) set with
   * setBaseAndExtent/collapse shadows the core's answer for as long as it
   * stands, so the second click into an editable region would still type
   * where the first one left off. Drop it on the way in, in the CAPTURE
   * phase: an editor that places its own selection from its mousedown
   * handler then does so afterwards and wins, which is the order that
   * makes both kinds of caret work. */
  global.addEventListener('mousedown', function (e) {
    var n = e.target;

    while (n) {
      if (n.nodeType === 1 && n.isContentEditable) {
        try {
          global.getSelection().removeAllRanges();
        } catch (err) { }
        return;
      }
      n = n.parentNode;
    }
  }, true);
})
