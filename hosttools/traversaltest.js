/* Host-side test for the polyfill's DOM Traversal + Range section
 * (NodeIterator / TreeWalker / Range), run with:  node hosttools/traversaltest.js
 *
 * Provides a minimal DOM over plain objects, with synchronous
 * DOMNodeRemoved/DOMNodeInserted bubbling to the document -- the same
 * contract libdom gives the real polyfill -- then replays the Acid3
 * traversal and range subtests (1-3, 6, 7, 9, 11-13 essentials).
 */
'use strict';
const fs = require('fs');
const path = require('path');

/* ---------------- mini-DOM ---------------- */
let docCounter = 0;
function Node(doc, type, name) {
  this.nodeType = type;
  this.nodeName = name;
  this.ownerDocument = doc;
  this.parentNode = null;
  this.childNodes = [];
  this.data = undefined;
  this.attrs = {};
  this._listeners = {};
}
Object.defineProperties(Node.prototype, {
  firstChild: { get() { return this.childNodes[0] || null; } },
  lastChild: { get() { return this.childNodes[this.childNodes.length - 1] || null; } },
  nextSibling: { get() {
    if (!this.parentNode) return null;
    const k = this.parentNode.childNodes.indexOf(this);
    return this.parentNode.childNodes[k + 1] || null;
  } },
  previousSibling: { get() {
    if (!this.parentNode) return null;
    const k = this.parentNode.childNodes.indexOf(this);
    return k > 0 ? this.parentNode.childNodes[k - 1] : null;
  } },
  tagName: { get() { return this.nodeType === 1 ? this.nodeName : undefined; } },
  title: {
    get() { return this.attrs.title; },
    set(v) { this.attrs.title = String(v); }
  },
});
Node.prototype.addEventListener = function (type, fn) {
  (this._listeners[type] = this._listeners[type] || []).push(fn);
};
Node.prototype._fire = function (type, target) {
  /* bubble from target to the tree root (mirrors libdom) */
  let n = target;
  while (n) {
    const ls = n._listeners[type];
    if (ls) for (const fn of ls.slice()) fn({ target: target, type: type });
    n = n.parentNode;
  }
};
Node.prototype.removeChild = function (child) {
  if (child.parentNode !== this) throw new Error('NotFound');
  this._fire('DOMNodeRemoved', child);
  const k = this.childNodes.indexOf(child);
  this.childNodes.splice(k, 1);
  child.parentNode = null;
  return child;
};
Node.prototype.insertBefore = function (node, ref) {
  if (node.nodeType === 11) {
    const kids = node.childNodes.slice();
    for (const k of kids) this.insertBefore(k, ref);
    return node;
  }
  if (node.parentNode) node.parentNode.removeChild(node);
  let k = ref ? this.childNodes.indexOf(ref) : this.childNodes.length;
  if (k < 0) throw new Error('NotFound');
  this.childNodes.splice(k, 0, node);
  node.parentNode = this;
  this._fire('DOMNodeInserted', node);
  return node;
};
Node.prototype.appendChild = function (node) { return this.insertBefore(node, null); };
Node.prototype.cloneNode = function (deep) {
  const doc = this.ownerDocument || this;
  const c = new Node(doc, this.nodeType, this.nodeName);
  c.data = this.data;
  c.attrs = Object.assign({}, this.attrs);
  if (deep) for (const kid of this.childNodes) c.appendChild(kid.cloneNode(true));
  return c;
};
Node.prototype.getElementsByTagName = function (tag) {
  const out = [];
  (function walk(n) {
    for (const k of n.childNodes) {
      if (k.nodeType === 1 && (tag === '*' || k.nodeName === tag)) out.push(k);
      walk(k);
    }
  })(this);
  return out;
};

function Document() {
  Node.call(this, null, 9, '#document');
  this.ownerDocument = null;
}
Document.prototype = Object.create(Node.prototype);
Document.prototype.createElement = function (n) { return new Node(this, 1, n); };
Document.prototype.createTextNode = function (d) {
  const t = new Node(this, 3, '#text'); t.data = String(d); return t;
};
Document.prototype.createComment = function (d) {
  const c = new Node(this, 8, '#comment'); c.data = String(d); return c;
};
Document.prototype.createDocumentFragment = function () {
  return new Node(this, 11, '#document-fragment');
};
Object.defineProperties(Document.prototype, {
  documentElement: { get() {
    return this.childNodes.find(c => c.nodeType === 1) || null;
  } },
  body: { get() {
    const de = this.documentElement;
    return de ? de.childNodes.find(c => c.nodeName === 'body') || null : null;
  } },
});

function newTestDocument() {
  const doc = new Document();
  const html = doc.createElement('html');
  doc.appendChild(html);
  const head = doc.createElement('head');
  html.appendChild(head);
  const title = doc.createElement('title');
  head.appendChild(title);
  const body = doc.createElement('body');
  html.appendChild(body);
  return doc;
}

/* clones for chardata in the polyfill use cloneNode(false) then .data=... */

/* ---------------- load the polyfill section ---------------- */
const polyfill = fs.readFileSync(path.join(__dirname,
  '../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/polyfill.js'),
  'utf8');
const startMark = '/* ---- DOM Traversal and DOM Range';
/* Cut at the NEXT section banner, not at the end of the file. The
 * old end mark was the file's closing `}(this));`, so every section
 * added after this one came along for the ride and the harness died
 * in whichever of them referenced a helper defined elsewhere
 * (`needsCtor is not defined`, from the DOMMatrix section). */
const start = polyfill.indexOf(startMark);
let end = polyfill.indexOf('\n  /* ---- ', start + 10);
if (end < 0) end = polyfill.indexOf('\n}(this));', start);
if (start < 0 || end < 0) throw new Error('section markers not found');
const sectionSrc = polyfill.slice(start, end);

const globalObj = { document: newTestDocument() };
globalObj.Document = Document;
const defs = {};
function runSection() {
  const fn = new Function('section', 'defOn', 'def', 'warn', 'describe',
                          'global', 'Document', sectionSrc);
  fn(function section(f) { f(); },
     function defOn(obj, name, value) {
       Object.defineProperty(obj, name, { value, writable: true, configurable: true });
       return true;
     },
     function def(name, value) { defs[name] = value; globalObj[name] = value; },
     function warn(m) { console.log('WARN:', m); },
     function describe(e) { return String(e); },
     globalObj, Document);
}
runSection();

/* ---------------- harness ---------------- */
let failures = 0;
function assert(cond, msg) {
  if (!cond) { failures++; console.log('FAIL:', msg); }
}
function assertEquals(a, b, msg) {
  if (a != b) { failures++; console.log('FAIL:', msg, '-- got', a && a.nodeName || a, 'want', b && b.nodeName || b); }
}

/* ---- Acid3 test 1 essentials (filter exception forwarding) ---- */
(function () {
  const doc = newTestDocument();
  let iteration = 0;
  const exc = 'Roses';
  const test = function () {
    iteration += 1;
    switch (iteration) {
      case 1: case 3: case 4: case 6: case 7: case 8: case 9: case 14: case 15: throw exc;
      case 2: case 5: case 10: case 11: case 12: case 13: return true;
      default: throw 0;
    }
  };
  const check = function (o, method) {
    let ok = false;
    try { o[method](); } catch (e) { if (e === exc) ok = true; }
    assert(ok, 'test1: ' + method + ' did not forward exception (iteration ' + iteration + ')');
  };
  const i = doc.createNodeIterator(doc.documentElement, 0xFFFFFFFF, test, true);
  check(i, 'nextNode');
  assertEquals(i.nextNode(), doc.documentElement, 'test1: i.nextNode()');
  check(i, 'previousNode');
  const w = doc.createTreeWalker(doc.documentElement, 0xFFFFFFFF, test, true);
  check(w, 'nextNode');
  assertEquals(w.nextNode(), doc.documentElement.firstChild, 'test1: w.nextNode()');
  check(w, 'previousNode');
  check(w, 'firstChild');
  check(w, 'lastChild');
  check(w, 'nextSibling');
  assertEquals(iteration, 9, 'test1: iterations went wrong');
  assertEquals(w.previousSibling(), null, 'test1: w.previousSibling()');
  assertEquals(iteration, 9, 'test1: filter called for previousSibling');
  assertEquals(w.lastChild(), doc.getElementsByTagName('title')[0], 'test1: w.lastChild()');
  assertEquals(w.nextSibling(), null, 'test1: w.nextSibling()');
  assertEquals(iteration, 11, 'test1: filter calls for nextSibling');
  assertEquals(w.parentNode(), doc.documentElement.firstChild, 'test1: w.parentNode()');
  assertEquals(w.nextSibling(), doc.documentElement.lastChild, 'test1: w.nextSibling() #2');
  check(w, 'previousSibling');
  check(w, 'parentNode');
})();

/* ---- Acid3 test 2 (removal during iteration) ---- */
(function () {
  let count = 0;
  const expect = function (n, node1, node2) {
    count += 1;
    assert(n == count, 'test2: reached expectation ' + n + ' when expecting ' + count);
    assertEquals(node1, node2, 'test2: expectation ' + count);
  };
  const doc = newTestDocument();
  const t1 = doc.body.appendChild(doc.createElement('t1'));
  const t2 = doc.body.appendChild(doc.createElement('t2'));
  const t3 = doc.body.appendChild(doc.createElement('t3'));
  const t4 = doc.body.appendChild(doc.createElement('t4'));
  let callCount = 0;
  const filterFunctions = [
    function (node) { expect(1, node, doc.body); return true; },
    function (node) { expect(3, node, t1); return true; },
    function (node) { expect(5, node, t2); return true; },
    function (node) { expect(7, node, t3); doc.body.removeChild(t4); return true; },
    function (node) { expect(9, node, t4); return true; },
    function (node) { expect(11, node, t4); doc.body.removeChild(t4); return 2; },
    function (node) { expect(12, node, t3); return true; },
    function (node) { expect(14, node, t2); doc.body.removeChild(t2); return true; },
    function (node) { expect(16, node, t1); return true; },
  ];
  const i = doc.createNodeIterator(doc.documentElement.lastChild, 0xFFFFFFFF,
    function (node) { return filterFunctions[callCount++](node); }, true);
  expect(2, i.nextNode(), doc.body);
  expect(4, i.nextNode(), t1);
  expect(6, i.nextNode(), t2);
  expect(8, i.nextNode(), t3);
  doc.body.appendChild(t4);
  expect(10, i.nextNode(), t4);
  expect(13, i.previousNode(), t3);
  expect(15, i.previousNode(), t2);
  expect(17, i.previousNode(), t1);
})();

/* ---- Acid3 test 3 (the infinite iterator) ---- */
(function () {
  const doc = newTestDocument();
  for (let i = 0; i < 5; i += 1) {
    doc.body.appendChild(doc.createElement('section'));
    doc.body.lastChild.title = i;
  }
  let count = 0;
  const test = function () {
    if (count > 3 && count < 12)
      doc.body.appendChild(doc.body.firstChild);
    count += 1;
    return (count % 2 == 0) ? 1 : 2;
  };
  const i = doc.createNodeIterator(doc.body, 0xFFFFFFFF, test, true);
  assertEquals(i.nextNode().title, '0', 'test3: failure 1');
  assertEquals(i.nextNode().title, '2', 'test3: failure 2');
  assertEquals(i.nextNode().title, '4', 'test3: failure 3');
  assertEquals(i.nextNode().title, '1', 'test3: failure 4');
  assertEquals(i.nextNode().title, '3', 'test3: failure 5');
  assertEquals(i.nextNode().title, '0', 'test3: failure 6');
  assertEquals(i.nextNode().title, '2', 'test3: failure 7');
  assertEquals(i.nextNode(), null, 'test3: failure 8');
})();

/* ---- Acid3 test 6 (walking outside a tree) ---- */
(function () {
  const doc = newTestDocument();
  const p = doc.createElement('p');
  doc.body.appendChild(p);
  const b = doc.body;
  const w = doc.createTreeWalker(b, 0xFFFFFFFF, null, true);
  assertEquals(w.currentNode, b, 'test6: currentNode');
  assertEquals(w.lastChild(), p, 'test6: lastChild()');
  assertEquals(w.previousNode(), b, 'test6: previousNode()');
  doc.documentElement.removeChild(b);
  assertEquals(w.lastChild(), p, 'test6: lastChild after removal');
  assertEquals(w.nextNode(), null, 'test6: nextNode into end of subtree');
  doc.documentElement.appendChild(p);
  assertEquals(w.previousNode(), doc.getElementsByTagName('title')[0], 'test6: regrafting');
  p.appendChild(b);
  assertEquals(w.nextNode(), p, 'test6: retrace steps');
  assertEquals(w.nextNode(), b, 'test6: step back into root');
  assertEquals(w.previousNode(), null, 'test6: rootish position');
})();

/* ---- Acid3 test 7 essentials (basic ranges) ---- */
(function () {
  const document = globalObj.document;
  const r = document.createRange();
  assert(r, 'test7: range not created');
  assert(r.collapsed, 'test7: new range not collapsed');
  assertEquals(r.commonAncestorContainer, document, 'test7: common ancestor');
  assertEquals(r.startContainer, document, 'test7: startContainer');
  assertEquals(r.startOffset, 0, 'test7: startOffset');
  assert(r.cloneContents(), 'test7: cloneContents');
  assertEquals(r.cloneContents().childNodes.length, 0, 'test7: clone empty');
  assertEquals(r.cloneRange().toString(), '', 'test7: clone stringify');
  r.collapse(true);
  assertEquals(r.compareBoundaryPoints(r.START_TO_END, r.cloneRange()), 0, 'test7: cbp');
  r.deleteContents();
  assertEquals(r.extractContents().childNodes.length, 0, 'test7: extract empty');
  const endOffset = r.endOffset;
  r.insertNode(document.createComment('commented inserted to test ranges'));
  r.setEnd(r.endContainer, endOffset + 1);
  try {
    assert(!r.collapsed, 'test7: collapsed after insert');
    assertEquals(r.commonAncestorContainer, document, 'test7: ca after insert');
    assertEquals(r.startContainer, document, 'test7: sc after insert');
    assertEquals(r.startOffset, 0, 'test7: so after insert');
    assertEquals(r.endContainer, document, 'test7: ec after insert');
    assertEquals(r.endOffset, 1, 'test7: eo after insert');
  } finally {
    document.removeChild(document.firstChild);
  }
})();

/* ---- Acid3 test 8 (moving boundary points; createDocument stand-in) ---- */
(function () {
  const doc = new Document();
  const root = doc.createElement('root');
  doc.appendChild(root);
  const e1 = doc.createElement('e');
  root.appendChild(e1);
  const e2 = doc.createElement('e');
  root.appendChild(e2);
  const e3 = doc.createElement('e');
  root.appendChild(e3);
  const r = doc.createRange();
  r.setStart(e2, 0);
  r.setEnd(e3, 0);
  assert(!r.collapsed, 'test8: non-empty range claims collapsed');
  r.setEnd(e1, 0);
  assert(r.collapsed, 'test8: setEnd did not collapse');
  assertEquals(r.startContainer, e1, 'test8: sc after setEnd');
  r.setStartBefore(e3);
  assert(r.collapsed, 'test8: setStartBefore did not collapse');
  assertEquals(r.startContainer, root, 'test8: sc after setStartBefore');
  assertEquals(r.startOffset, 2, 'test8: so after setStartBefore');
  r.setEndAfter(root);
  assert(!r.collapsed, 'test8: setEndAfter did not uncollapse');
  assertEquals(r.endContainer, doc, 'test8: ec after setEndAfter');
  assertEquals(r.endOffset, 1, 'test8: eo after setEndAfter');
  r.setStartAfter(e2);
  assertEquals(r.startContainer, root, 'test8: sc after setStartAfter');
  assertEquals(r.startOffset, 2, 'test8: so after setStartAfter');
  let msg = '';
  try {
    r.setEndBefore(doc);
    msg = 'no exception thrown for setEndBefore() the document itself';
  } catch (e) {
    if (e.code != e.INVALID_NODE_TYPE_ERR)
      msg = 'wrong exception raised from setEndBefore()';
  }
  assert(msg == '', 'test8: ' + msg);
  r.collapse(false);
  assert(r.collapsed, 'test8: collapse()');
  assertEquals(r.startContainer, doc, 'test8: sc after collapse');
  assertEquals(r.startOffset, 1, 'test8: so after collapse');
  r.selectNodeContents(root);
  assertEquals(r.startContainer, root, 'test8: sc after snc');
  assertEquals(r.endOffset, 3, 'test8: eo after snc');
})();

/* ---- Acid3 test 9 (extractContents in a Document) ---- */
(function () {
  const doc = newTestDocument();
  const h1 = doc.createElement('h1');
  const t1 = doc.createTextNode('Hello ');
  h1.appendChild(t1);
  const em = doc.createElement('em');
  const t2 = doc.createTextNode('Wonderful');
  em.appendChild(t2);
  h1.appendChild(em);
  const t3 = doc.createTextNode(' Kitty');
  h1.appendChild(t3);
  doc.body.appendChild(h1);
  const p = doc.createElement('p');
  const t4 = doc.createTextNode('How are you?');
  p.appendChild(t4);
  doc.body.appendChild(p);
  const r = doc.createRange();
  r.selectNodeContents(doc);
  assertEquals(r.toString(), 'Hello Wonderful KittyHow are you?', 'test9: toString whole doc');
  r.setStart(t2, 6);
  r.setEnd(p, 0);
  assertEquals(r.toString(), 'ful Kitty', 'test9: toString crossing text nodes');
  const f = r.extractContents();
  assertEquals(f.nodeType, 11, 'test9: failure 1');
  assert(f.childNodes.length == 2, 'test9: expected two children, got ' + f.childNodes.length);
  assertEquals(f.childNodes[0].tagName, 'h1', 'test9: failure 3');
  assert(f.childNodes[0] != h1, 'test9: failure 4');
  assertEquals(f.childNodes[0].childNodes.length, 2, 'test9: failure 5');
  assertEquals(f.childNodes[0].childNodes[0].tagName, 'em', 'test9: failure 6');
  assert(f.childNodes[0].childNodes[0] != em, 'test9: failure 7');
  assertEquals(f.childNodes[0].childNodes[0].childNodes.length, 1, 'test9: failure 8');
  assertEquals(f.childNodes[0].childNodes[0].childNodes[0].data, 'ful', 'test9: failure 9');
  assert(f.childNodes[0].childNodes[0].childNodes[0] != t2, 'test9: failure 10');
  assertEquals(f.childNodes[0].childNodes[1], t3, 'test9: failure 11');
  assertEquals(f.childNodes[1].tagName, 'p', 'test9: failure 13');
  assertEquals(f.childNodes[1].childNodes.length, 0, 'test9: failure 14');
  assert(f.childNodes[1] != p, 'test9: failure 15');
})();

/* ---- Acid3 test 11 (ranges and comments) ---- */
(function () {
  let msg;
  const doc = newTestDocument();
  const c1 = doc.createComment('11111');
  doc.appendChild(c1);
  const r = doc.createRange();
  r.selectNode(c1);
  msg = 'wrong exception raised';
  try {
    r.surroundContents(doc.createElement('a'));
    msg = 'no exception raised';
  } catch (e) {
    if (e.code == 3) msg = '';
  }
  assert(msg == '', 'test11: surround into Document: ' + msg);
  const c2 = doc.createComment('22222');
  doc.body.appendChild(c2);
  const c3 = doc.createComment('33333');
  doc.body.appendChild(c3);
  r.setStart(c2, 2);
  r.setEnd(c3, 3);
  msg = 'wrong exception raised';
  try {
    r.surroundContents(doc.createElement('a'));
    msg = 'no exception raised';
  } catch (e) {
    msg = '';
  }
  assert(msg == '', 'test11: surround comment halves: ' + msg);
  assertEquals(r.toString(), '', 'test11: comments returned text');
})();

/* ---- Acid3 test 12 (ranges under mutations: insertion) ---- */
(function () {
  const doc = newTestDocument();
  const p = doc.createElement('p');
  const t1 = doc.createTextNode('12345');
  p.appendChild(t1);
  const t2 = doc.createTextNode('ABCDE');
  p.appendChild(t2);
  doc.body.appendChild(p);
  const r = doc.createRange();
  r.setStart(p.firstChild, 2);
  r.setEnd(p.firstChild, 3);
  assert(!r.collapsed, 'test12: collapsed at start');
  assertEquals(r.commonAncestorContainer, p.firstChild, 'test12: ca at start');
  assertEquals(r.toString(), '3', 'test12: stringify');
  r.insertNode(p.lastChild);
  assertEquals(p.childNodes.length, 3, 'test12: child count');
  assertEquals(p.childNodes[0], t1, 'test12: first node');
  assertEquals(p.childNodes[0].data, '12', 'test12: first node contents');
  assertEquals(p.childNodes[1], t2, 'test12: second node');
  assertEquals(p.childNodes[1].data, 'ABCDE', 'test12: second node data');
  assertEquals(p.childNodes[2].data, '345', 'test12: third node contents');
  assert(!r.collapsed, 'test12: collapsed after insertion');
  assert(r.toString().match(/^ABCDE/), 'test12: range text after insert: ' + r.toString());
})();

/* ---- Acid3 test 13 (ranges under mutations: deletion) ---- */
(function () {
  const doc = newTestDocument();
  const p = doc.createElement('p');
  p.appendChild(doc.createTextNode('12345'));
  doc.body.appendChild(p);
  const r = doc.createRange();
  r.setEnd(doc.body, 1);
  r.setStart(p.firstChild, 2);
  assert(!r.collapsed, 'test13: collapsed at start');
  assertEquals(r.commonAncestorContainer, doc.body, 'test13: ca');
  doc.body.removeChild(p);
  assert(r.collapsed, 'test13: collapsed after deletion');
  assertEquals(r.startContainer, doc.body, 'test13: sc after deletion');
  assertEquals(r.startOffset, 0, 'test13: so after deletion');
})();

if (failures === 0) {
  console.log('ALL PASS');
} else {
  console.log(failures + ' FAILURES');
  process.exit(1);
}
