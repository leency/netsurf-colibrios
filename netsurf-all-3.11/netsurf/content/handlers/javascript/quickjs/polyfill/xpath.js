/* ---- XPath: document.evaluate() and XPathResult -------------------------
 *
 * There was no XPath at all. `XPathResult is not defined` is what google
 * maps died on (2026-09-04 sweep: it took out the timer that builds the
 * map canvas), and it is a ReferenceError rather than a missing method
 * because the constants live on the interface object -- pages write
 * `XPathResult.FIRST_ORDERED_NODE_TYPE` as the fourth argument, so the
 * name is read before evaluate() is ever called.
 *
 * This is a complete XPath 1.0 engine over whatever DOM the bindings
 * expose: lexer, recursive-descent parser, and an evaluator that reaches
 * for nothing beyond parentNode/firstChild/nextSibling/attributes. It
 * deliberately does not route through querySelectorAll -- XPath's axes
 * (ancestor, following, preceding, attribute) and its predicates have no
 * CSS spelling, and half the reason a page reaches for XPath is that CSS
 * could not express what it wants.
 *
 * Two places need care in an HTML document:
 *
 *  - name tests compare against localName, which HTML lowercases, so
 *    `//div` matches and `//DIV` does not -- same as every browser.
 *  - document order has to be computed here. libdom's
 *    compareDocumentPosition() is the stub that made Node::contains walk
 *    the parent chain by hand (Node.bnd), so it cannot be leaned on;
 *    order comes from the child-index path to the root instead, with
 *    attributes ordered before their element's children.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, defOn = nsk.defOn;

  var DOC = typeof Document === 'function' ? Document.prototype : null;

  if (DOC === null) { return; }

  var ELEMENT = 1, ATTRIBUTE = 2, TEXT = 3, CDATA = 4, PI = 7,
      COMMENT = 8, DOCUMENT = 9, FRAGMENT = 11;

  /* -- lexer ---------------------------------------------------------- */

  /* The one context-sensitive rule in the grammar (XPath 1.0 s3.7): after
   * anything but `@ :: ( [ ,` or another operator, a bare `*` is
   * multiplication and `and`/`or`/`div`/`mod` are operators. Everywhere
   * else they are a wildcard and ordinary names. */
  var OPERATOR_NAMES = { 'and': 1, 'or': 1, 'div': 1, 'mod': 1 };

  function isNameStart(c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           c === '_' || c.charCodeAt(0) > 127;
  }

  function isNameChar(c) {
    return isNameStart(c) || (c >= '0' && c <= '9') ||
           c === '-' || c === '.';
  }

  function isDigit(c) { return c >= '0' && c <= '9'; }

  function xpErr(msg) {
    var e = new Error(msg);

    e.name = 'SyntaxError';
    e.code = 12;			/* SYNTAX_ERR */
    return e;
  }

  function tokenize(src) {
    var toks = [], i = 0, n = src.length, c, j, name, prevOperand = false;

    while (i < n) {
      c = src.charAt(i);
      if (c === ' ' || c === '\t' || c === '\r' || c === '\n') {
        i++;
        continue;
      }
      if (c === '"' || c === "'") {
        j = src.indexOf(c, i + 1);
        if (j < 0) { throw xpErr('unterminated string in XPath'); }
        toks.push({ t: 'str', v: src.substring(i + 1, j) });
        i = j + 1;
        prevOperand = true;
        continue;
      }
      if (isDigit(c) || (c === '.' && isDigit(src.charAt(i + 1)))) {
        j = i;
        while (j < n && isDigit(src.charAt(j))) { j++; }
        if (src.charAt(j) === '.') {
          j++;
          while (j < n && isDigit(src.charAt(j))) { j++; }
        }
        toks.push({ t: 'num', v: parseFloat(src.substring(i, j)) });
        i = j;
        prevOperand = true;
        continue;
      }
      if (c === '$') {
        j = i + 1;
        while (j < n && (isNameChar(src.charAt(j)) ||
                         src.charAt(j) === ':')) { j++; }
        toks.push({ t: 'var', v: src.substring(i + 1, j) });
        i = j;
        prevOperand = true;
        continue;
      }
      if (isNameStart(c)) {
        j = i;
        while (j < n && isNameChar(src.charAt(j))) { j++; }
        /* A QName's colon, but not the `::` of an axis. */
        if (src.charAt(j) === ':' && src.charAt(j + 1) !== ':') {
          j++;
          if (src.charAt(j) === '*') {
            j++;
          } else {
            while (j < n && isNameChar(src.charAt(j))) { j++; }
          }
        }
        name = src.substring(i, j);
        i = j;
        if (prevOperand &&
            Object.prototype.hasOwnProperty.call(OPERATOR_NAMES, name)) {
          toks.push({ t: 'op', v: name });
          prevOperand = false;
        } else {
          toks.push({ t: 'name', v: name });
          prevOperand = true;
        }
        continue;
      }
      if (c === '*') {
        i++;
        if (prevOperand) {
          toks.push({ t: 'op', v: '*' });
          prevOperand = false;
        } else {
          toks.push({ t: 'name', v: '*' });
          prevOperand = true;
        }
        continue;
      }
      j = src.substr(i, 2);
      if (j === '//' || j === '::' || j === '..' || j === '!=' ||
          j === '<=' || j === '>=') {
        toks.push({ t: 'op', v: j });
        i += 2;
        prevOperand = false;
        continue;
      }
      if ('/()[]@,|+-=<>.'.indexOf(c) >= 0) {
        toks.push({ t: 'op', v: c });
        i++;
        /* `)` and `]` close an operand; `.` IS one. */
        prevOperand = (c === ')' || c === ']' || c === '.');
        continue;
      }
      throw xpErr("unexpected character '" + c + "' in XPath");
    }
    return toks;
  }

  /* -- parser --------------------------------------------------------- */

  var AXES = {
    'ancestor': 1, 'ancestor-or-self': 1, 'attribute': 1, 'child': 1,
    'descendant': 1, 'descendant-or-self': 1, 'following': 1,
    'following-sibling': 1, 'namespace': 1, 'parent': 1, 'preceding': 1,
    'preceding-sibling': 1, 'self': 1
  };
  var NODE_TYPES = {
    'node': 1, 'text': 1, 'comment': 1, 'processing-instruction': 1
  };

  function Parser(toks) {
    this.toks = toks;
    this.i = 0;
  }

  Parser.prototype.peek = function (k) {
    return this.toks[this.i + (k || 0)] || null;
  };

  Parser.prototype.isOp = function (v, k) {
    var t = this.peek(k);

    return t !== null && t.t === 'op' && t.v === v;
  };

  Parser.prototype.eat = function (v) {
    if (!this.isOp(v)) {
      throw xpErr("expected '" + v + "' in XPath");
    }
    this.i++;
  };

  Parser.prototype.parse = function () {
    var e = this.expr();

    if (this.i !== this.toks.length) {
      throw xpErr('trailing junk in XPath');
    }
    return e;
  };

  Parser.prototype.expr = function () { return this.orExpr(); };

  function binaryLevel(name, ops, next) {
    Parser.prototype[name] = function () {
      var left = this[next](), t;

      for (;;) {
        t = this.peek();
        if (t === null || t.t !== 'op' ||
            !Object.prototype.hasOwnProperty.call(ops, t.v)) {
          return left;
        }
        this.i++;
        left = { k: 'bin', op: t.v, l: left, r: this[next]() };
      }
    };
  }

  binaryLevel('orExpr', { 'or': 1 }, 'andExpr');
  binaryLevel('andExpr', { 'and': 1 }, 'eqExpr');
  binaryLevel('eqExpr', { '=': 1, '!=': 1 }, 'relExpr');
  binaryLevel('relExpr', { '<': 1, '>': 1, '<=': 1, '>=': 1 }, 'addExpr');
  binaryLevel('addExpr', { '+': 1, '-': 1 }, 'mulExpr');
  binaryLevel('mulExpr', { '*': 1, 'div': 1, 'mod': 1 }, 'unaryExpr');

  Parser.prototype.unaryExpr = function () {
    if (this.isOp('-')) {
      this.i++;
      return { k: 'neg', e: this.unaryExpr() };
    }
    return this.unionExpr();
  };

  Parser.prototype.unionExpr = function () {
    var left = this.pathExpr();

    while (this.isOp('|')) {
      this.i++;
      left = { k: 'union', l: left, r: this.pathExpr() };
    }
    return left;
  };

  /* A path is a location path unless it starts with something only a
   * FilterExpr can start with: a literal, a number, a variable, `(`, or a
   * function call -- `name(` that is not one of the four node types. */
  Parser.prototype.startsFilter = function () {
    var t = this.peek();

    if (t === null) { return false; }
    if (t.t === 'str' || t.t === 'num' || t.t === 'var') { return true; }
    if (t.t === 'op' && t.v === '(') { return true; }
    if (t.t === 'name' && this.isOp('(', 1)) {
      return !Object.prototype.hasOwnProperty.call(NODE_TYPES, t.v);
    }
    return false;
  };

  Parser.prototype.pathExpr = function () {
    var filter, steps;

    if (!this.startsFilter()) {
      return { k: 'path', abs: this.absolute(), steps: this.locationPath() };
    }
    filter = this.filterExpr();
    if (this.isOp('/') || this.isOp('//')) {
      steps = this.relativeTail();
      return { k: 'path', abs: false, base: filter, steps: steps };
    }
    return filter;
  };

  Parser.prototype.absolute = function () {
    return this.isOp('/') || this.isOp('//');
  };

  /* `/`, `//`, `/step`, `//step`, `step`. `//x` is
   * `/descendant-or-self::node()/x`. */
  Parser.prototype.locationPath = function () {
    var steps = [];

    if (this.isOp('/')) {
      this.i++;
      if (this.atStepStart()) { steps = this.steps(); }
      return steps;
    }
    if (this.isOp('//')) {
      this.i++;
      steps.push(descendantOrSelfStep());
      return steps.concat(this.steps());
    }
    return this.steps();
  };

  Parser.prototype.relativeTail = function () {
    var steps = [];

    if (this.isOp('//')) {
      this.i++;
      steps.push(descendantOrSelfStep());
    } else {
      this.eat('/');
    }
    return steps.concat(this.steps());
  };

  function descendantOrSelfStep() {
    return {
      axis: 'descendant-or-self',
      test: { k: 'type', name: 'node' },
      preds: []
    };
  }

  Parser.prototype.atStepStart = function () {
    var t = this.peek();

    if (t === null) { return false; }
    if (t.t === 'name') { return true; }
    return t.t === 'op' && (t.v === '@' || t.v === '.' || t.v === '..' ||
                            t.v === '*');
  };

  Parser.prototype.steps = function () {
    var out = [this.step()];

    for (;;) {
      if (this.isOp('/')) {
        this.i++;
      } else if (this.isOp('//')) {
        this.i++;
        out.push(descendantOrSelfStep());
      } else {
        return out;
      }
      out.push(this.step());
    }
  };

  Parser.prototype.step = function () {
    var t = this.peek(), axis = 'child', test, preds = [];

    if (this.isOp('.')) {
      this.i++;
      return { axis: 'self', test: { k: 'type', name: 'node' }, preds: [] };
    }
    if (this.isOp('..')) {
      this.i++;
      return { axis: 'parent', test: { k: 'type', name: 'node' },
               preds: [] };
    }
    if (this.isOp('@')) {
      this.i++;
      axis = 'attribute';
    } else if (t !== null && t.t === 'name' && this.isOp('::', 1)) {
      if (!Object.prototype.hasOwnProperty.call(AXES, t.v)) {
        throw xpErr("unknown XPath axis '" + t.v + "'");
      }
      axis = t.v;
      this.i += 2;
    }
    test = this.nodeTest();
    while (this.isOp('[')) {
      this.i++;
      preds.push(this.expr());
      this.eat(']');
    }
    return { axis: axis, test: test, preds: preds };
  };

  Parser.prototype.nodeTest = function () {
    var t = this.peek(), colon, arg;

    if (t === null || t.t !== 'name') {
      throw xpErr('expected a node test in XPath');
    }
    this.i++;
    if (Object.prototype.hasOwnProperty.call(NODE_TYPES, t.v) &&
        this.isOp('(')) {
      this.i++;
      arg = null;
      if (t.v === 'processing-instruction' && this.peek() !== null &&
          this.peek().t === 'str') {
        arg = this.peek().v;
        this.i++;
      }
      this.eat(')');
      return { k: 'type', name: t.v, arg: arg };
    }
    colon = t.v.indexOf(':');
    if (colon < 0) {
      return { k: 'name', prefix: null, local: t.v };
    }
    return { k: 'name', prefix: t.v.substring(0, colon),
             local: t.v.substring(colon + 1) };
  };

  Parser.prototype.filterExpr = function () {
    var e = this.primaryExpr();

    while (this.isOp('[')) {
      this.i++;
      e = { k: 'filter', e: e, pred: this.expr() };
      this.eat(']');
    }
    return e;
  };

  Parser.prototype.primaryExpr = function () {
    var t = this.peek(), args = [], name;

    if (t === null) { throw xpErr('unexpected end of XPath'); }
    if (t.t === 'str') { this.i++; return { k: 'str', v: t.v }; }
    if (t.t === 'num') { this.i++; return { k: 'num', v: t.v }; }
    if (t.t === 'var') { this.i++; return { k: 'varref', name: t.v }; }
    if (t.t === 'op' && t.v === '(') {
      this.i++;
      var e = this.expr();
      this.eat(')');
      return e;
    }
    if (t.t === 'name' && this.isOp('(', 1)) {
      name = t.v;
      this.i += 2;
      if (!this.isOp(')')) {
        for (;;) {
          args.push(this.expr());
          if (!this.isOp(',')) { break; }
          this.i++;
        }
      }
      this.eat(')');
      return { k: 'call', name: name, args: args };
    }
    throw xpErr('unexpected token in XPath');
  };

  /* -- DOM helpers ----------------------------------------------------- */

  function ownerDoc(n) {
    return n.nodeType === DOCUMENT ? n : n.ownerDocument;
  }

  function parentOf(n) {
    /* An attribute's parent on the parent axis is its element, even
     * though attr.parentNode is null. */
    if (n.nodeType === ATTRIBUTE) {
      return n.ownerElement || null;
    }
    return n.parentNode || null;
  }

  function attrsOf(el) {
    var out = [], a = el.attributes, i;

    if (!a) { return out; }
    for (i = 0; i < a.length; i++) { out.push(a[i]); }
    return out;
  }

  function childrenOf(n) {
    var out = [], c;

    if (n.nodeType === ATTRIBUTE) { return out; }
    for (c = n.firstChild; c; c = c.nextSibling) { out.push(c); }
    return out;
  }

  function localNameOf(n) {
    if (n.localName !== undefined && n.localName !== null) {
      return n.localName;
    }
    return String(n.nodeName || '');
  }

  /* The QName XPath means by name(), which is NOT nodeName: an element's
   * nodeName is upper-cased in HTML, and Chrome answers `ul` for
   * name(//ul) where nodeName says `UL`. Only elements, attributes and
   * processing instructions have one at all. */
  function expandedName(n) {
    var t = n.nodeType, prefix;

    if (t === ELEMENT || t === ATTRIBUTE) {
      prefix = n.prefix;
      return (prefix ? prefix + ':' : '') + localNameOf(n);
    }
    if (t === PI) {
      return String(n.target || n.nodeName || '');
    }
    return '';
  }

  /* The string-value of a node (XPath 1.0 s5). */
  function stringValue(n) {
    var t = n.nodeType, out, c;

    if (t === ATTRIBUTE) {
      return String(n.value !== undefined ? n.value : (n.nodeValue || ''));
    }
    if (t === TEXT || t === CDATA || t === COMMENT || t === PI) {
      return String(n.nodeValue !== undefined && n.nodeValue !== null ?
                    n.nodeValue : (n.data || ''));
    }
    if (n.textContent !== undefined && n.textContent !== null) {
      return String(n.textContent);
    }
    out = '';
    for (c = n.firstChild; c; c = c.nextSibling) {
      if (c.nodeType !== COMMENT && c.nodeType !== PI) {
        out += stringValue(c);
      }
    }
    return out;
  }

  /* Document order. The index path from the root identifies a position
   * without needing compareDocumentPosition, which libdom does not
   * implement; attributes sort before their element's children, which is
   * what the spec asks for and what -1 - index gives. */
  function orderKey(n) {
    var key = [], p, sibs, i;

    while (n) {
      p = parentOf(n);
      if (p === null) {
        key.unshift(0);
        break;
      }
      if (n.nodeType === ATTRIBUTE) {
        sibs = attrsOf(p);
        i = sibs.indexOf(n);
        key.unshift(-1 - (i < 0 ? 0 : i));
      } else {
        i = 0;
        for (sibs = p.firstChild; sibs && sibs !== n;
             sibs = sibs.nextSibling) {
          i++;
        }
        key.unshift(i);
      }
      n = p;
    }
    return key;
  }

  function compareKeys(a, b) {
    var i, n = Math.min(a.length, b.length);

    for (i = 0; i < n; i++) {
      if (a[i] !== b[i]) { return a[i] < b[i] ? -1 : 1; }
    }
    return a.length - b.length;
  }

  /* Sort into document order and drop duplicates. Nodes reached twice are
   * routine -- `//a//b` and every union produce them. */
  function docOrder(nodes) {
    var wrapped = [], i, out = [];

    if (nodes.length < 2) { return nodes; }
    for (i = 0; i < nodes.length; i++) {
      wrapped.push({ n: nodes[i], k: orderKey(nodes[i]) });
    }
    wrapped.sort(function (a, b) { return compareKeys(a.k, b.k); });
    for (i = 0; i < wrapped.length; i++) {
      if (i === 0 || wrapped[i].n !== wrapped[i - 1].n) {
        out.push(wrapped[i].n);
      }
    }
    return out;
  }

  /* -- axes ------------------------------------------------------------ */

  function descendants(n, out) {
    var c;

    for (c = n.firstChild; c; c = c.nextSibling) {
      out.push(c);
      descendants(c, out);
    }
    return out;
  }

  var REVERSE_AXES = {
    'ancestor': 1, 'ancestor-or-self': 1, 'preceding': 1,
    'preceding-sibling': 1
  };

  function walkAxis(axis, node) {
    var out = [], p, c, i, all;

    switch (axis) {
    case 'self':
      return [node];
    case 'child':
      return childrenOf(node);
    case 'parent':
      p = parentOf(node);
      return p ? [p] : [];
    case 'attribute':
      return node.nodeType === ELEMENT ? attrsOf(node) : [];
    case 'namespace':
      /* Not modelled: no binding exposes the namespace axis, and no page
       * has been seen to use it. An empty node-set is a wrong answer, but
       * it is a wrong answer that does not throw. */
      return [];
    case 'descendant':
      return descendants(node, []);
    case 'descendant-or-self':
      out.push(node);
      return descendants(node, out);
    case 'ancestor':
      for (p = parentOf(node); p; p = parentOf(p)) { out.push(p); }
      return out;
    case 'ancestor-or-self':
      for (p = node; p; p = parentOf(p)) { out.push(p); }
      return out;
    case 'following-sibling':
      if (node.nodeType === ATTRIBUTE) { return out; }
      for (c = node.nextSibling; c; c = c.nextSibling) { out.push(c); }
      return out;
    case 'preceding-sibling':
      if (node.nodeType === ATTRIBUTE) { return out; }
      for (c = node.previousSibling; c; c = c.previousSibling) {
        out.push(c);
      }
      return out;
    case 'following':
      /* Everything after the context node in document order, minus its
       * own descendants. Built by walking up and taking each ancestor's
       * following siblings' subtrees, which keeps it linear in the answer
       * rather than in the document. */
      for (c = node; c; c = parentOf(c)) {
        for (p = c.nextSibling; p; p = p.nextSibling) {
          out.push(p);
          descendants(p, out);
        }
      }
      return out;
    case 'preceding':
      /* The mirror image, and the one place where reading the whole
       * document is hard to avoid: `preceding` excludes ancestors, so the
       * subtrees have to be collected from the top and then trimmed. */
      all = [];
      for (c = node; c; c = parentOf(c)) {
        for (p = c.previousSibling; p; p = p.previousSibling) {
          all.push(p);
          descendants(p, all);
        }
      }
      return docOrder(all).reverse();
    }
    return out;
  }

  /* -- node tests ------------------------------------------------------ */

  function principalType(axis) {
    return axis === 'attribute' ? ATTRIBUTE : ELEMENT;
  }

  function nsForPrefix(prefix, ctx) {
    var r = ctx.resolver;

    if (prefix === null) { return null; }
    if (r === null || r === undefined) { return null; }
    if (typeof r === 'function') { return r(prefix) || null; }
    if (typeof r.lookupNamespaceURI === 'function') {
      return r.lookupNamespaceURI(prefix) || null;
    }
    return null;
  }

  function testNode(node, test, axis, ctx) {
    var t = node.nodeType, want, ns, local;

    if (test.k === 'type') {
      switch (test.name) {
      case 'node': return true;
      case 'text': return t === TEXT || t === CDATA;
      case 'comment': return t === COMMENT;
      case 'processing-instruction':
        return t === PI &&
               (test.arg === null || test.arg === undefined ||
                String(node.target || node.nodeName) === test.arg);
      }
      return false;
    }
    want = principalType(axis);
    if (t !== want) { return false; }
    if (test.local === '*' && test.prefix === null) { return true; }
    if (test.prefix !== null) {
      ns = nsForPrefix(test.prefix, ctx);
      if (ns === null) {
        throw xpErr("no namespace for prefix '" + test.prefix + "'");
      }
      if ((node.namespaceURI || null) !== ns) { return false; }
      /* A prefixed test names a foreign element, and foreign names are
       * case-sensitive: `//svg:clipPath` matches and `//svg:clippath`
       * does not. */
      return test.local === '*' || localNameOf(node) === test.local;
    }
    /* An UNPREFIXED test is HTML-only, and case-insensitive within it.
     * XPath 1.0 has no default namespace, and taken literally that would
     * make `//div` match nothing at all in an HTML document -- so every
     * browser treats an unprefixed test as "the HTML namespace, compared
     * without regard to case". The visible consequences, both checked
     * against Chrome: `//DIV` finds the div, and `//circle` does NOT find
     * an inline SVG's <circle> -- that one needs a resolver and a prefix.
     *
     * The namespace test mirrors Element.bnd's own htmlns rule (null or
     * xhtml), because parser-built elements here may carry no namespace
     * at all. */
    ns = node.namespaceURI || null;
    if (ns !== null && ns !== 'http://www.w3.org/1999/xhtml') {
      return false;
    }
    return localNameOf(node).toLowerCase() === test.local.toLowerCase();
  }

  /* -- value coercion -------------------------------------------------- */

  function isNodeSet(v) {
    return Object.prototype.toString.call(v) === '[object Array]';
  }

  function toBoolean(v) {
    if (isNodeSet(v)) { return v.length > 0; }
    if (typeof v === 'number') { return !(v === 0 || isNaN(v)); }
    if (typeof v === 'string') { return v.length > 0; }
    return !!v;
  }

  function toStringValue(v) {
    if (isNodeSet(v)) {
      return v.length === 0 ? '' : stringValue(docOrder(v)[0]);
    }
    if (typeof v === 'number') { return numberToString(v); }
    if (typeof v === 'boolean') { return v ? 'true' : 'false'; }
    return String(v);
  }

  function numberToString(n) {
    if (isNaN(n)) { return 'NaN'; }
    if (n === Infinity) { return 'Infinity'; }
    if (n === -Infinity) { return '-Infinity'; }
    return String(n);
  }

  function toNumber(v) {
    var s;

    if (typeof v === 'number') { return v; }
    if (typeof v === 'boolean') { return v ? 1 : 0; }
    s = toStringValue(v).replace(/^[\s\r\n\t]+|[\s\r\n\t]+$/g, '');
    if (s === '' || !/^-?(\d+(\.\d*)?|\.\d+)$/.test(s)) { return NaN; }
    return parseFloat(s);
  }

  /* -- functions ------------------------------------------------------- */

  function argNodeSet(v, name) {
    if (!isNodeSet(v)) {
      throw xpErr(name + '() wants a node-set');
    }
    return v;
  }

  var FUNCS = {
    'last': function (ctx) { return ctx.size; },
    'position': function (ctx) { return ctx.position; },
    'count': function (ctx, a) { return argNodeSet(a[0], 'count').length; },
    'id': function (ctx, a) {
      var ids = isNodeSet(a[0]) ?
            a[0].map(stringValue).join(' ') : toStringValue(a[0]);
      var doc = ownerDoc(ctx.node), out = [], i, el;
      var parts = ids.split(/[\s\r\n\t]+/);

      if (!doc || typeof doc.getElementById !== 'function') { return out; }
      for (i = 0; i < parts.length; i++) {
        if (parts[i] === '') { continue; }
        el = doc.getElementById(parts[i]);
        if (el) { out.push(el); }
      }
      return docOrder(out);
    },
    'local-name': function (ctx, a) {
      var n = a.length ? argNodeSet(a[0], 'local-name') : [ctx.node];

      return n.length === 0 ? '' : localNameOf(docOrder(n)[0]);
    },
    'namespace-uri': function (ctx, a) {
      var n = a.length ? argNodeSet(a[0], 'namespace-uri') : [ctx.node];

      return n.length === 0 ? '' :
        String(docOrder(n)[0].namespaceURI || '');
    },
    'name': function (ctx, a) {
      var n = a.length ? argNodeSet(a[0], 'name') : [ctx.node];

      return n.length === 0 ? '' : expandedName(docOrder(n)[0]);
    },
    'string': function (ctx, a) {
      return a.length ? toStringValue(a[0]) : stringValue(ctx.node);
    },
    'concat': function (ctx, a) {
      var out = '', i;

      for (i = 0; i < a.length; i++) { out += toStringValue(a[i]); }
      return out;
    },
    'starts-with': function (ctx, a) {
      return toStringValue(a[0]).indexOf(toStringValue(a[1])) === 0;
    },
    'ends-with': function (ctx, a) {	/* XPath 2.0, but pages write it */
      var s = toStringValue(a[0]), t = toStringValue(a[1]);

      return t === '' || s.substring(s.length - t.length) === t;
    },
    'contains': function (ctx, a) {
      return toStringValue(a[0]).indexOf(toStringValue(a[1])) >= 0;
    },
    'substring-before': function (ctx, a) {
      var s = toStringValue(a[0]), i = s.indexOf(toStringValue(a[1]));

      return i < 0 ? '' : s.substring(0, i);
    },
    'substring-after': function (ctx, a) {
      var s = toStringValue(a[0]), t = toStringValue(a[1]),
          i = s.indexOf(t);

      return i < 0 ? '' : s.substring(i + t.length);
    },
    'substring': function (ctx, a) {
      var s = toStringValue(a[0]), start = xpRound(toNumber(a[1])), len;

      if (isNaN(start)) { return ''; }
      if (a.length < 3) {
        return s.substring(Math.max(start - 1, 0));
      }
      len = xpRound(toNumber(a[2]));
      if (isNaN(len)) { return ''; }
      /* Both ends are computed before clamping, so substring('12345',0,3)
       * is '12' and not '123'. */
      return s.substring(Math.max(start - 1, 0),
                         Math.max(start - 1 + len, 0));
    },
    'string-length': function (ctx, a) {
      return (a.length ? toStringValue(a[0]) :
              stringValue(ctx.node)).length;
    },
    'normalize-space': function (ctx, a) {
      var s = a.length ? toStringValue(a[0]) : stringValue(ctx.node);

      return s.replace(/[\s\r\n\t]+/g, ' ')
              .replace(/^ +| +$/g, '');
    },
    'translate': function (ctx, a) {
      var s = toStringValue(a[0]), from = toStringValue(a[1]),
          to = toStringValue(a[2]), out = '', i, j;

      for (i = 0; i < s.length; i++) {
        j = from.indexOf(s.charAt(i));
        if (j < 0) { out += s.charAt(i); }
        else if (j < to.length) { out += to.charAt(j); }
      }
      return out;
    },
    'boolean': function (ctx, a) { return toBoolean(a[0]); },
    'not': function (ctx, a) { return !toBoolean(a[0]); },
    'true': function () { return true; },
    'false': function () { return false; },
    /* `xml:lang` in the XML namespace, and nothing else. HTML's own `lang`
     * attribute is NOT what XPath's lang() reads, and neither is an
     * `xml:lang` written into HTML source -- the HTML parser gives that
     * one the literal name "xml:lang" and no namespace. Chrome answers
     * false for both, so this does too; the function only ever means
     * anything in a document parsed as XML. */
    'lang': function (ctx, a) {
      var want = toStringValue(a[0]).toLowerCase(), n, v;
      var XML_NS = 'http://www.w3.org/XML/1998/namespace';

      for (n = ctx.node; n; n = parentOf(n)) {
        if (n.nodeType !== ELEMENT) { continue; }
        v = typeof n.getAttributeNS === 'function' ?
          n.getAttributeNS(XML_NS, 'lang') : null;
        if (v) {
          v = String(v).toLowerCase();
          return v === want || v.indexOf(want + '-') === 0;
        }
      }
      return false;
    },
    'number': function (ctx, a) {
      return a.length ? toNumber(a[0]) : toNumber(stringValue(ctx.node));
    },
    'sum': function (ctx, a) {
      var n = argNodeSet(a[0], 'sum'), out = 0, i;

      for (i = 0; i < n.length; i++) { out += toNumber(stringValue(n[i])); }
      return out;
    },
    'floor': function (ctx, a) { return Math.floor(toNumber(a[0])); },
    'ceiling': function (ctx, a) { return Math.ceil(toNumber(a[0])); },
    'round': function (ctx, a) { return xpRound(toNumber(a[0])); }
  };

  /* XPath rounds half UP, including for negatives: round(-1.5) is -1. */
  function xpRound(n) {
    if (isNaN(n) || n === Infinity || n === -Infinity) { return n; }
    return Math.floor(n + 0.5);
  }

  /* -- evaluator -------------------------------------------------------- */

  function compareOp(op, l, r) {
    var i, j, ls, rs;

    /* A node-set on either side compares existentially: true if ANY of
     * its nodes' string-values satisfies the comparison. */
    if (isNodeSet(l) && isNodeSet(r)) {
      ls = l.map(stringValue);
      rs = r.map(stringValue);
      for (i = 0; i < ls.length; i++) {
        for (j = 0; j < rs.length; j++) {
          if (compareScalar(op, ls[i], rs[j])) { return true; }
        }
      }
      return false;
    }
    if (isNodeSet(l) || isNodeSet(r)) {
      var set = isNodeSet(l) ? l : r, other = isNodeSet(l) ? r : l;
      var flip = !isNodeSet(l);

      for (i = 0; i < set.length; i++) {
        var sv = stringValue(set[i]);
        var a = flip ? other : sv, b = flip ? sv : other;

        if (typeof other === 'number') {
          a = flip ? other : toNumber(sv);
          b = flip ? toNumber(sv) : other;
        } else if (typeof other === 'boolean') {
          a = flip ? other : sv.length > 0;
          b = flip ? sv.length > 0 : other;
        }
        if (compareScalar(op, a, b)) { return true; }
      }
      return false;
    }
    return compareScalar(op, l, r);
  }

  function compareScalar(op, l, r) {
    if (op === '=' || op === '!=') {
      if (typeof l === 'boolean' || typeof r === 'boolean') {
        l = toBoolean(l);
        r = toBoolean(r);
      } else if (typeof l === 'number' || typeof r === 'number') {
        l = toNumber(l);
        r = toNumber(r);
      } else {
        l = toStringValue(l);
        r = toStringValue(r);
      }
      return op === '=' ? l === r : l !== r;
    }
    l = toNumber(l);
    r = toNumber(r);
    switch (op) {
    case '<': return l < r;
    case '<=': return l <= r;
    case '>': return l > r;
    case '>=': return l >= r;
    }
    return false;
  }

  function evalNode(ast, ctx) {
    var l, r, i, out, sub;

    switch (ast.k) {
    case 'num': return ast.v;
    case 'str': return ast.v;
    case 'neg': return -toNumber(evalNode(ast.e, ctx));
    case 'varref':
      throw xpErr('XPath variables are not supported');
    case 'bin':
      if (ast.op === 'or') {
        return toBoolean(evalNode(ast.l, ctx)) ||
               toBoolean(evalNode(ast.r, ctx));
      }
      if (ast.op === 'and') {
        return toBoolean(evalNode(ast.l, ctx)) &&
               toBoolean(evalNode(ast.r, ctx));
      }
      l = evalNode(ast.l, ctx);
      r = evalNode(ast.r, ctx);
      switch (ast.op) {
      case '=': case '!=': case '<': case '<=': case '>': case '>=':
        return compareOp(ast.op, l, r);
      case '+': return toNumber(l) + toNumber(r);
      case '-': return toNumber(l) - toNumber(r);
      case '*': return toNumber(l) * toNumber(r);
      case 'div': return toNumber(l) / toNumber(r);
      case 'mod': return toNumber(l) % toNumber(r);
      }
      throw xpErr("unknown XPath operator '" + ast.op + "'");
    case 'union':
      l = evalNode(ast.l, ctx);
      r = evalNode(ast.r, ctx);
      if (!isNodeSet(l) || !isNodeSet(r)) {
        throw xpErr('| wants node-sets on both sides');
      }
      return docOrder(l.concat(r));
    case 'call':
      if (!Object.prototype.hasOwnProperty.call(FUNCS, ast.name)) {
        throw xpErr("unknown XPath function '" + ast.name + "()'");
      }
      out = [];
      for (i = 0; i < ast.args.length; i++) {
        out.push(evalNode(ast.args[i], ctx));
      }
      return FUNCS[ast.name](ctx, out);
    case 'filter':
      sub = evalNode(ast.e, ctx);
      if (!isNodeSet(sub)) {
        throw xpErr('a predicate wants a node-set');
      }
      return applyPredicate(docOrder(sub), ast.pred, ctx);
    case 'path':
      return evalPath(ast, ctx);
    }
    throw xpErr('bad XPath node');
  }

  function evalPath(ast, ctx) {
    var current, i, base;

    if (ast.base !== undefined) {
      base = evalNode(ast.base, ctx);
      if (!isNodeSet(base)) {
        throw xpErr('a path wants a node-set on its left');
      }
      current = docOrder(base);
    } else if (ast.abs) {
      current = [ownerDoc(ctx.node) || ctx.node];
    } else {
      current = [ctx.node];
    }
    for (i = 0; i < ast.steps.length; i++) {
      current = evalStep(ast.steps[i], current, ctx);
    }
    return current;
  }

  function evalStep(step, input, ctx) {
    var out = [], i, j, cand, kept, reverse;

    reverse = Object.prototype.hasOwnProperty.call(REVERSE_AXES, step.axis);
    for (i = 0; i < input.length; i++) {
      cand = walkAxis(step.axis, input[i]);
      kept = [];
      for (j = 0; j < cand.length; j++) {
        if (testNode(cand[j], step.test, step.axis, ctx)) {
          kept.push(cand[j]);
        }
      }
      for (j = 0; j < step.preds.length; j++) {
        kept = applyPredicate(kept, step.preds[j], ctx, reverse);
      }
      out = out.concat(kept);
    }
    return docOrder(out);
  }

  /* `position()` counts along the axis, so a reverse axis numbers from the
   * context node outwards -- ancestor::*[1] is the parent, not <html>. The
   * candidate list already arrives in axis order, so position is just the
   * index in it. */
  function applyPredicate(nodes, pred, ctx, reverse) {
    var out = [], i, v, sub;

    for (i = 0; i < nodes.length; i++) {
      sub = {
        node: nodes[i],
        position: i + 1,
        size: nodes.length,
        resolver: ctx.resolver
      };
      v = evalNode(pred, sub);
      if (typeof v === 'number') {
        if (xpRound(v) === i + 1) { out.push(nodes[i]); }
      } else if (toBoolean(v)) {
        out.push(nodes[i]);
      }
    }
    if (reverse) { /* order is preserved; docOrder() sorts at the end */ }
    return out;
  }

  /* -- XPathResult ------------------------------------------------------ */

  var ANY_TYPE = 0, NUMBER_TYPE = 1, STRING_TYPE = 2, BOOLEAN_TYPE = 3,
      UNORDERED_NODE_ITERATOR_TYPE = 4, ORDERED_NODE_ITERATOR_TYPE = 5,
      UNORDERED_NODE_SNAPSHOT_TYPE = 6, ORDERED_NODE_SNAPSHOT_TYPE = 7,
      ANY_UNORDERED_NODE_TYPE = 8, FIRST_ORDERED_NODE_TYPE = 9;

  function typeErr(msg) {
    var e = new Error(msg);

    e.name = 'TypeError';
    e.code = 52;			/* TYPE_ERR */
    return e;
  }

  function XPathResultImpl(value, type) {
    var nodes;

    if (type === ANY_TYPE) {
      if (isNodeSet(value)) { type = UNORDERED_NODE_ITERATOR_TYPE; }
      else if (typeof value === 'number') { type = NUMBER_TYPE; }
      else if (typeof value === 'boolean') { type = BOOLEAN_TYPE; }
      else { type = STRING_TYPE; }
    }
    if (type >= UNORDERED_NODE_ITERATOR_TYPE && !isNodeSet(value)) {
      throw typeErr('XPath expression did not produce a node-set');
    }
    this.resultType = type;
    this._value = value;
    this._i = 0;
    nodes = isNodeSet(value) ? value : null;
    this._nodes = nodes;
    this.invalidIteratorState = false;
  }

  function accessor(name, get) {
    Object.defineProperty(XPathResultImpl.prototype, name, {
      get: get, enumerable: true, configurable: true
    });
  }

  accessor('numberValue', function () {
    if (this.resultType !== NUMBER_TYPE) {
      throw typeErr('not a number result');
    }
    return toNumber(this._value);
  });
  accessor('stringValue', function () {
    if (this.resultType !== STRING_TYPE) {
      throw typeErr('not a string result');
    }
    return toStringValue(this._value);
  });
  accessor('booleanValue', function () {
    if (this.resultType !== BOOLEAN_TYPE) {
      throw typeErr('not a boolean result');
    }
    return toBoolean(this._value);
  });
  accessor('singleNodeValue', function () {
    if (this.resultType !== ANY_UNORDERED_NODE_TYPE &&
        this.resultType !== FIRST_ORDERED_NODE_TYPE) {
      throw typeErr('not a single-node result');
    }
    return this._nodes.length ? this._nodes[0] : null;
  });
  accessor('snapshotLength', function () {
    if (this.resultType !== UNORDERED_NODE_SNAPSHOT_TYPE &&
        this.resultType !== ORDERED_NODE_SNAPSHOT_TYPE) {
      throw typeErr('not a snapshot result');
    }
    return this._nodes.length;
  });

  XPathResultImpl.prototype.iterateNext = function () {
    if (this.resultType !== UNORDERED_NODE_ITERATOR_TYPE &&
        this.resultType !== ORDERED_NODE_ITERATOR_TYPE) {
      throw typeErr('not an iterator result');
    }
    return this._i < this._nodes.length ? this._nodes[this._i++] : null;
  };

  XPathResultImpl.prototype.snapshotItem = function (i) {
    if (this.resultType !== UNORDERED_NODE_SNAPSHOT_TYPE &&
        this.resultType !== ORDERED_NODE_SNAPSHOT_TYPE) {
      throw typeErr('not a snapshot result');
    }
    i = i >>> 0;
    return i < this._nodes.length ? this._nodes[i] : null;
  };

  var CONSTANTS = {
    ANY_TYPE: ANY_TYPE, NUMBER_TYPE: NUMBER_TYPE,
    STRING_TYPE: STRING_TYPE, BOOLEAN_TYPE: BOOLEAN_TYPE,
    UNORDERED_NODE_ITERATOR_TYPE: UNORDERED_NODE_ITERATOR_TYPE,
    ORDERED_NODE_ITERATOR_TYPE: ORDERED_NODE_ITERATOR_TYPE,
    UNORDERED_NODE_SNAPSHOT_TYPE: UNORDERED_NODE_SNAPSHOT_TYPE,
    ORDERED_NODE_SNAPSHOT_TYPE: ORDERED_NODE_SNAPSHOT_TYPE,
    ANY_UNORDERED_NODE_TYPE: ANY_UNORDERED_NODE_TYPE,
    FIRST_ORDERED_NODE_TYPE: FIRST_ORDERED_NODE_TYPE
  };

  /* The constants sit on the interface object AND on the prototype, the
   * way the IDL's `const` members do -- `result.ORDERED_NODE_SNAPSHOT_TYPE`
   * is a real reading of them. */
  (function () {
    var k;

    for (k in CONSTANTS) {
      if (Object.prototype.hasOwnProperty.call(CONSTANTS, k)) {
        XPathResultImpl[k] = CONSTANTS[k];
        XPathResultImpl.prototype[k] = CONSTANTS[k];
      }
    }
  }());

  /* -- the entry points -------------------------------------------------- */

  var cache = {}, cacheKeys = [];

  function compile(src) {
    var ast;

    src = String(src);
    if (Object.prototype.hasOwnProperty.call(cache, src)) {
      return cache[src];
    }
    ast = new Parser(tokenize(src)).parse();
    /* A page that evaluates in a loop -- which is the usual shape, one
     * expression per row of a table -- would otherwise re-parse every
     * time. Bounded so a generated expression per call cannot grow it
     * without limit. */
    if (cacheKeys.length >= 128) { delete cache[cacheKeys.shift()]; }
    cacheKeys.push(src);
    cache[src] = ast;
    return ast;
  }

  function runXPath(src, contextNode, resolver, type) {
    var ast = compile(src), ctx, value;

    if (!contextNode || contextNode.nodeType === undefined) {
      throw typeErr('evaluate() wants a context node');
    }
    ctx = { node: contextNode, position: 1, size: 1, resolver: resolver };
    value = evalNode(ast, ctx);
    if (isNodeSet(value)) { value = docOrder(value); }
    return new XPathResultImpl(value, type === undefined || type === null ?
                               ANY_TYPE : (type | 0));
  }

  function XPathExpressionImpl(src, resolver) {
    this._src = String(src);
    this._resolver = resolver;
    compile(this._src);		/* parse now, so errors surface here */
  }

  XPathExpressionImpl.prototype.evaluate =
    function (contextNode, type /* , result */) {
      return runXPath(this._src, contextNode, this._resolver, type);
    };

  function XPathEvaluatorImpl() { }

  XPathEvaluatorImpl.prototype.createExpression = function (src, resolver) {
    return new XPathExpressionImpl(src, resolver);
  };
  XPathEvaluatorImpl.prototype.createNSResolver = function (node) {
    return makeResolver(node);
  };
  XPathEvaluatorImpl.prototype.evaluate =
    function (src, contextNode, resolver, type /* , result */) {
      return runXPath(src, contextNode, resolver, type);
    };

  /* createNSResolver(node) answers from the node's own declarations. The
   * DOM has lookupNamespaceURI() where the bindings provide it; walking
   * xmlns attributes is the fallback, and is what an HTML document with an
   * inline <svg> actually needs. */
  function makeResolver(node) {
    return {
      lookupNamespaceURI: function (prefix) {
        var n, v;

        prefix = prefix === null || prefix === undefined ? '' :
          String(prefix);
        if (node && typeof node.lookupNamespaceURI === 'function') {
          v = node.lookupNamespaceURI(prefix === '' ? null : prefix);
          if (v) { return v; }
        }
        for (n = node; n; n = parentOf(n)) {
          if (n.nodeType !== ELEMENT || !n.getAttribute) { continue; }
          v = prefix === '' ? n.getAttribute('xmlns') :
            n.getAttribute('xmlns:' + prefix);
          if (v) { return v; }
        }
        if (prefix === 'xml') {
          return 'http://www.w3.org/XML/1998/namespace';
        }
        return null;
      }
    };
  }

  defOn(DOC, 'evaluate',
        function (src, contextNode, resolver, type /* , result */) {
          return runXPath(src, contextNode, resolver, type);
        });
  defOn(DOC, 'createExpression', function (src, resolver) {
    return new XPathExpressionImpl(src, resolver);
  });
  defOn(DOC, 'createNSResolver', function (node) {
    return makeResolver(node);
  });

  def('XPathResult', XPathResultImpl);
  def('XPathExpression', XPathExpressionImpl);
  def('XPathEvaluator', XPathEvaluatorImpl);
  /* XPathNSResolver is a callback interface in the IDL, so there is no
   * constructor to publish and nothing reads one. */
})
