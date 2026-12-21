/* Unit tests for the MutationObserver implementation in the polyfill
 * (polyfill/mutation-observer.js).
 *
 * Run with:  node hosttools/mutobstest.js
 *
 * The observer is pure JS over four DOM events, so the half worth testing on
 * the host is "given this sequence of libdom mutation events, are the records
 * right" -- a failure here is a diff instead of a screenshot from an emulator.
 * tests/jscheck.html covers the same ground in the browser, where it also
 * proves the C side (MutationEvent's getters, the prototype mapping in
 * dukky.c) actually delivers the events.
 *
 * The implementation is EXTRACTED from the polyfill rather than copied, so this
 * test cannot drift from the code that ships. The fake DOM below reproduces
 * libdom's dispatch order deliberately, because the observer depends on it:
 *   - DOMNodeInserted fires with the node already linked (siblings readable);
 *   - DOMNodeRemoved fires with the node unlinked from its old siblings'
 *     pointers but its own previous/next still intact;
 *   - DOMCharacterDataModified fires BEFORE the value is replaced;
 *   - all four bubble up the parent chain.
 */
'use strict';

const fs = require('fs');
const path = require('path');

const POLYFILL = path.join(__dirname,
	'../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/polyfill/mutation-observer.js');

/* ---- extract the implementation -------------------------------------- */

function extractBlock(src, needle) {
	const at = src.indexOf(needle);

	if (at < 0) {
		throw new Error('cannot find "' + needle + '" in ' + POLYFILL);
	}

	let i = src.indexOf('{', at);
	let depth = 0;

	for (let j = i; j < src.length; j++) {
		const c = src[j];

		/* The block is hand-written and brace-balanced outside of
		 * strings and comments; only those three need skipping. */
		if (c === '"' || c === "'") {
			j = skipString(src, j);
			continue;
		}
		if (c === '/' && src[j + 1] === '*') {
			j = src.indexOf('*/', j) + 1;
			continue;
		}
		if (c === '/' && src[j + 1] === '/') {
			j = src.indexOf('\n', j);
			continue;
		}
		if (c === '{') { depth++; }
		if (c === '}') {
			depth--;
			if (depth === 0) {
				return src.slice(i + 1, j);
			}
		}
	}
	throw new Error('unbalanced braces after "' + needle + '"');
}

function skipString(src, at) {
	const quote = src[at];

	for (let i = at + 1; i < src.length; i++) {
		if (src[i] === '\\') { i++; continue; }
		if (src[i] === quote) { return i; }
	}
	throw new Error('unterminated string literal');
}

const impl = extractBlock(fs.readFileSync(POLYFILL, 'utf8'),
			  "needsCtor('MutationObserver'");

/* ---- fake DOM -------------------------------------------------------- */

let nextId = 1;

/* Attr nodes only ever appear as the target of the insertion/removal events
 * libdom dispatches for them; nodeType 2 is all the observer looks at. */
function fakeAttr(name, owner) {
	/* parentNode is the element: libdom links an Attr to its element, so
	 * the event bubbles to it, which is how a childList observer on the
	 * element gets to see it at all. */
	return { nodeType: 2, nodeName: name, parentNode: owner,
		 previousSibling: null, nextSibling: null, listeners: {} };
}

class FakeNode {
	constructor(name) {
		this.nodeName = name;
		this.tagName = name;
		this.nodeType = 1;
		this.id = nextId++;
		this.childNodes = [];
		this.parentNode = null;
		this.previousSibling = null;
		this.nextSibling = null;
		this.attrs = {};
		this.listeners = {};
	}

	addEventListener(type, fn) {
		(this.listeners[type] = this.listeners[type] || []).push(fn);
	}

	removeEventListener(type, fn) {
		const l = this.listeners[type];

		if (l === undefined) { return; }
		const at = l.indexOf(fn);
		if (at >= 0) { l.splice(at, 1); }
		if (l.length === 0) { delete this.listeners[type]; }
	}

	/* Bubbling, the way libdom does it: collect the ancestor chain first,
	 * then call. */
	dispatch(evt) {
		const chain = [];

		for (let n = evt.target; n !== null; n = n.parentNode) {
			chain.push(n);
		}
		for (const n of chain) {
			const l = n.listeners[evt.type];

			if (l === undefined) { continue; }
			for (const fn of l.slice(0)) { fn.call(n, evt); }
		}
	}

	relink() {
		this.childNodes.forEach((c, i) => {
			c.previousSibling = i > 0 ? this.childNodes[i - 1] : null;
			c.nextSibling = i + 1 < this.childNodes.length ?
				this.childNodes[i + 1] : null;
		});
	}

	appendChild(node) {
		this.childNodes.push(node);
		node.parentNode = this;
		this.relink();
		/* Linked first, then announced. */
		this.dispatch({
			type: 'DOMNodeInserted', target: node, relatedNode: this
		});
		return node;
	}

	removeChild(node) {
		const at = this.childNodes.indexOf(node);

		if (at < 0) { throw new Error('not a child'); }
		const prev = node.previousSibling;
		const next = node.nextSibling;

		this.childNodes.splice(at, 1);
		this.relink();
		/* libdom leaves the removed node's own pointers and parent
		 * alone until after the event: that is the only moment at which
		 * previousSibling/nextSibling are still knowable. */
		node.previousSibling = prev;
		node.nextSibling = next;
		this.dispatch({
			type: 'DOMNodeRemoved', target: node, relatedNode: this
		});
		node.parentNode = null;
		node.previousSibling = null;
		node.nextSibling = null;
		return node;
	}

	setAttribute(name, value) {
		const had = Object.prototype.hasOwnProperty.call(this.attrs, name);
		const prev = had ? this.attrs[name] : null;

		this.attrs[name] = String(value);
		this.dispatch({
			type: 'DOMAttrModified',
			target: this,
			relatedNode: this,
			attrName: name,
			prevValue: prev,
			newValue: String(value),
			/* 1 MODIFICATION, 2 ADDITION, 3 REMOVAL */
			attrChange: had ? 1 : 2
		});
		if (!had) {
			/* An Attr is a Node in DOM Level 2, and libdom means it:
			 * a NEW attribute is also announced as an insertion at
			 * the Attr node, with the element as relatedNode. Which
			 * looks exactly like a new child unless the observer
			 * checks nodeType. */
			this.dispatch({
				type: 'DOMNodeInserted',
				target: fakeAttr(name, this),
				relatedNode: this
			});
		}
	}

	getAttribute(name) {
		return Object.prototype.hasOwnProperty.call(this.attrs, name) ?
			this.attrs[name] : null;
	}

	removeAttribute(name) {
		if (!Object.prototype.hasOwnProperty.call(this.attrs, name)) {
			return;
		}
		const prev = this.attrs[name];

		delete this.attrs[name];
		this.dispatch({
			type: 'DOMAttrModified',
			target: this,
			relatedNode: this,
			attrName: name,
			prevValue: prev,
			newValue: null,
			attrChange: 3
		});
		this.dispatch({
			type: 'DOMNodeRemoved',
			target: fakeAttr(name, this),
			relatedNode: this
		});
	}
}

class FakeText extends FakeNode {
	constructor(data) {
		super('#text');
		this.nodeType = 3;
		this._data = data;
	}

	get data() {
		return this._data;
	}

	set data(value) {
		const prev = this._data;

		/* Announced before the write, as libdom does it. */
		this.dispatch({
			type: 'DOMCharacterDataModified',
			target: this,
			relatedNode: null,
			prevValue: prev,
			newValue: String(value)
		});
		this._data = String(value);
	}
}

/* ---- instantiate the extracted implementation ------------------------ */

const fakeGlobal = { console: console };
const sandbox = {
	global: fakeGlobal,
	/* The real polyfill's helpers, with the same contracts. */
	needsCtor: () => true,
	withCallback: () => undefined,
	def: (name, value) => { fakeGlobal[name] = value; },
	tick: (fn) => { Promise.resolve().then(fn); },
	nsMicrotask: (fn) => { Promise.resolve().then(fn); }
};

new Function('global', 'needsCtor', 'withCallback', 'def', 'tick',
	'nsMicrotask', impl)(
	sandbox.global, sandbox.needsCtor, sandbox.withCallback,
	sandbox.def, sandbox.tick, sandbox.nsMicrotask);

const MutationObserver = fakeGlobal.MutationObserver;

if (typeof MutationObserver !== 'function') {
	console.error('extraction failed: no MutationObserver was defined');
	process.exit(1);
}

/* ---- harness --------------------------------------------------------- */

let total = 0, failed = 0;

function ok(name, cond, detail) {
	total++;
	if (cond) { return; }
	failed++;
	console.log('FAIL  ' + name + (detail === undefined ? '' : '  (' + detail + ')'));
}

function eq(name, got, want) {
	ok(name, got === want, 'got ' + String(got) + ', want ' + String(want));
}

function throwsType(name, fn) {
	let got = 'no throw';

	try {
		fn();
	} catch (e) {
		got = (e instanceof TypeError) ? 'TypeError' : String(e);
	}
	eq(name, got, 'TypeError');
}

/* Records are delivered from a microtask; two turns is enough for the
 * "callback mutates, gets a second batch" case. */
const settle = () => Promise.resolve().then().then().then();

function elem(name) { return new FakeNode(name || 'div'); }

/* ---- tests ----------------------------------------------------------- */

async function main() {
	/* childList: insertion */
	{
		const host = elem();
		const first = elem('span');
		host.appendChild(first);

		let seen = null;
		const mo = new MutationObserver((recs, obs) => {
			seen = recs;
			ok('callback gets the observer', obs === mo);
		});

		mo.observe(host, { childList: true });
		const added = elem('b');
		host.appendChild(added);

		ok('not delivered synchronously', seen === null);
		await settle();
		eq('insertion: one record', seen.length, 1);
		eq('insertion: type', seen[0].type, 'childList');
		ok('insertion: target is the parent', seen[0].target === host);
		eq('insertion: addedNodes.length', seen[0].addedNodes.length, 1);
		ok('insertion: addedNodes[0]', seen[0].addedNodes[0] === added);
		ok('insertion: addedNodes.item(0)',
		   seen[0].addedNodes.item(0) === added);
		eq('insertion: addedNodes.item(9) is null',
		   seen[0].addedNodes.item(9), null);
		eq('insertion: removedNodes empty', seen[0].removedNodes.length, 0);
		ok('insertion: previousSibling', seen[0].previousSibling === first);
		eq('insertion: nextSibling', seen[0].nextSibling, null);
		eq('insertion: attributeName', seen[0].attributeName, null);
		eq('insertion: attributeNamespace', seen[0].attributeNamespace, null);
		eq('insertion: oldValue', seen[0].oldValue, null);
		mo.disconnect();
	}

	/* childList: removal keeps the siblings it had */
	{
		const host = elem();
		const a = elem('i'), b = elem('i'), c = elem('i');
		host.appendChild(a);
		host.appendChild(b);
		host.appendChild(c);

		let seen = null;
		const mo = new MutationObserver((recs) => { seen = recs; });

		mo.observe(host, { childList: true });
		host.removeChild(b);
		await settle();

		eq('removal: one record', seen.length, 1);
		ok('removal: target is the parent', seen[0].target === host);
		eq('removal: removedNodes.length', seen[0].removedNodes.length, 1);
		ok('removal: removedNodes[0]', seen[0].removedNodes[0] === b);
		ok('removal: previousSibling', seen[0].previousSibling === a);
		ok('removal: nextSibling', seen[0].nextSibling === c);
		ok('removal: the node really is detached', b.parentNode === null);
		mo.disconnect();
	}

	/* batching: two mutations, one callback, in order */
	{
		const host = elem();
		let calls = 0, seen = null;
		const mo = new MutationObserver((recs) => { calls++; seen = recs; });

		mo.observe(host, { childList: true });
		const one = elem('b'), two = elem('i');
		host.appendChild(one);
		host.appendChild(two);
		await settle();

		eq('batching: one callback', calls, 1);
		eq('batching: two records', seen.length, 2);
		ok('batching: in mutation order',
		   seen[0].addedNodes[0] === one && seen[1].addedNodes[0] === two);
		mo.disconnect();
	}

	/* subtree off: only the observed node's own child list */
	{
		const host = elem();
		const child = elem();
		host.appendChild(child);

		const targets = [];
		const mo = new MutationObserver(
			(recs) => recs.forEach((r) => targets.push(r.target)));

		mo.observe(host, { childList: true });
		child.appendChild(elem('b'));   /* grandchild: ignored */
		host.appendChild(elem('u'));    /* direct: reported */
		await settle();

		eq('subtree off: one record', targets.length, 1);
		ok('subtree off: it is the observed node', targets[0] === host);
		mo.disconnect();
	}

	/* subtree on: the record's target is the real parent */
	{
		const host = elem();
		const child = elem();
		host.appendChild(child);

		let seen = null;
		const mo = new MutationObserver((recs) => { seen = recs; });

		mo.observe(host, { childList: true, subtree: true });
		child.appendChild(elem('b'));
		await settle();

		eq('subtree on: one record', seen.length, 1);
		ok('subtree on: target is the mutated parent', seen[0].target === child);
		mo.disconnect();
	}

	/* attributes */
	{
		const host = elem();
		host.setAttribute('data-x', 'before');

		let seen = null;
		const mo = new MutationObserver((recs) => { seen = recs; });

		mo.observe(host, { attributes: true });
		host.setAttribute('data-x', 'after');
		await settle();

		eq('attributes: one record', seen.length, 1);
		eq('attributes: type', seen[0].type, 'attributes');
		ok('attributes: target', seen[0].target === host);
		eq('attributes: attributeName', seen[0].attributeName, 'data-x');
		eq('attributes: oldValue withheld by default', seen[0].oldValue, null);
		mo.disconnect();
	}

	/* attributeOldValue implies attributes; an addition has no old value */
	{
		const host = elem();
		host.setAttribute('data-x', 'before');

		let seen = null;
		const mo = new MutationObserver((recs) => { seen = recs; });

		mo.observe(host, { attributeOldValue: true });
		host.setAttribute('data-x', 'after');
		host.setAttribute('data-new', 'fresh');
		host.removeAttribute('data-x');
		await settle();

		eq('attributeOldValue: three records', seen.length, 3);
		eq('attributeOldValue: modification', seen[0].oldValue, 'before');
		eq('attributeOldValue: addition is null', seen[1].oldValue, null);
		eq('attributeOldValue: removal', seen[2].oldValue, 'after');
		mo.disconnect();
	}

	/* An attribute is not a child. libdom announces a new Attr as an
	 * insertion too, and recording that as childList reported every
	 * setAttribute() of a new attribute as a phantom child. */
	{
		const host = elem();
		const types = [];
		const mo = new MutationObserver(
			(recs) => recs.forEach((r) => types.push(r.type)));

		mo.observe(host, { childList: true, attributes: true });
		host.setAttribute('data-new', '1');    /* addition */
		host.removeAttribute('data-new');      /* and removal */
		await settle();

		eq('attr is not a child: only attribute records',
		   types.join(','), 'attributes,attributes');
		mo.disconnect();
	}

	/* Same thing with childList alone: nothing at all should be reported. */
	{
		const host = elem();
		let calls = 0;
		const mo = new MutationObserver(() => { calls++; });

		mo.observe(host, { childList: true });
		host.setAttribute('data-new', '1');
		await settle();

		eq('attr with childList only: silent', calls, 0);
		mo.disconnect();
	}

	/* attributeFilter */
	{
		const host = elem();
		const names = [];
		const mo = new MutationObserver(
			(recs) => recs.forEach((r) => names.push(r.attributeName)));

		mo.observe(host, { attributes: true, attributeFilter: ['data-keep'] });
		host.setAttribute('data-drop', '1');
		host.setAttribute('data-keep', '2');
		host.setAttribute('data-drop', '3');
		await settle();

		eq('attributeFilter: only the listed name', names.join(','), 'data-keep');
		mo.disconnect();
	}

	/* characterData */
	{
		const host = elem();
		const text = new FakeText('before');
		host.appendChild(text);

		let seen = null;
		const mo = new MutationObserver((recs) => { seen = recs; });

		mo.observe(text, { characterDataOldValue: true });
		text.data = 'after';
		await settle();

		eq('characterData: one record', seen.length, 1);
		eq('characterData: type', seen[0].type, 'characterData');
		ok('characterData: target is the text node', seen[0].target === text);
		eq('characterData: oldValue', seen[0].oldValue, 'before');
		eq('characterData: target reads new by delivery time',
		   text.data, 'after');
		mo.disconnect();
	}

	/* characterData through subtree, without the old value */
	{
		const host = elem();
		const text = new FakeText('before');
		host.appendChild(text);

		let seen = null;
		const mo = new MutationObserver((recs) => { seen = recs; });

		mo.observe(host, { characterData: true, subtree: true });
		text.data = 'after';
		await settle();

		eq('characterData subtree: one record', seen.length, 1);
		ok('characterData subtree: target', seen[0].target === text);
		eq('characterData subtree: oldValue withheld', seen[0].oldValue, null);
		mo.disconnect();
	}

	/* takeRecords drains, and the callback then has nothing to say */
	{
		const host = elem();
		let calls = 0;
		const mo = new MutationObserver(() => { calls++; });

		mo.observe(host, { childList: true });
		host.appendChild(elem('b'));

		eq('takeRecords: available synchronously', mo.takeRecords().length, 1);
		eq('takeRecords: queue now empty', mo.takeRecords().length, 0);
		await settle();
		eq('takeRecords: callback not called', calls, 0);
		mo.disconnect();
	}

	/* disconnect drops what was queued and stops listening */
	{
		const host = elem();
		let calls = 0;
		const mo = new MutationObserver(() => { calls++; });

		mo.observe(host, { childList: true });
		host.appendChild(elem('b'));
		mo.disconnect();
		host.appendChild(elem('i'));
		await settle();

		eq('disconnect: callback never ran', calls, 0);
		eq('disconnect: nothing queued', mo.takeRecords().length, 0);
		/* The point of the listener bookkeeping: nothing left behind on
		 * the node either. */
		eq('disconnect: listeners removed from the node',
		   Object.keys(host.listeners).length, 0);
	}

	/* re-observing the same target replaces its options */
	{
		const host = elem();
		const types = [];
		const mo = new MutationObserver(
			(recs) => recs.forEach((r) => types.push(r.type)));

		mo.observe(host, { attributes: true });
		mo.observe(host, { childList: true });
		host.setAttribute('data-x', '1');
		host.appendChild(elem('b'));
		await settle();

		eq('re-observe: only the new options apply',
		   types.join(','), 'childList');
		eq('re-observe: no duplicate registration',
		   (host.listeners.DOMNodeInserted || []).length, 1);
		mo.disconnect();
	}

	/* two observers share one target's listeners */
	{
		const host = elem();
		let a = 0, b = 0;
		const mo1 = new MutationObserver((recs) => { a += recs.length; });
		const mo2 = new MutationObserver((recs) => { b += recs.length; });

		mo1.observe(host, { childList: true });
		mo2.observe(host, { childList: true });
		host.appendChild(elem('b'));
		await settle();

		eq('shared target: first observer', a, 1);
		eq('shared target: second observer', b, 1);

		mo1.disconnect();
		host.appendChild(elem('i'));
		await settle();

		eq('shared target: disconnected one stays quiet', a, 1);
		eq('shared target: the other still hears', b, 2);
		mo2.disconnect();
	}

	/* one observer, two targets */
	{
		const one = elem(), two = elem();
		const targets = [];
		const mo = new MutationObserver(
			(recs) => recs.forEach((r) => targets.push(r.target)));

		mo.observe(one, { childList: true });
		mo.observe(two, { childList: true });
		one.appendChild(elem('b'));
		two.appendChild(elem('i'));
		await settle();

		eq('two targets: both reported', targets.length, 2);
		ok('two targets: from both',
		   targets.indexOf(one) >= 0 && targets.indexOf(two) >= 0);
		mo.disconnect();
	}

	/* mutating from inside the callback: a further batch, no recursion */
	{
		const host = elem();
		let rounds = 0, second = null;
		const mo = new MutationObserver((recs) => {
			rounds++;
			if (rounds === 1) {
				host.appendChild(elem('i'));
				return;
			}
			second = recs;
		});

		mo.observe(host, { childList: true });
		host.appendChild(elem('b'));
		await settle();

		eq('reentrant: two deliveries', rounds, 2);
		eq('reentrant: second batch has the new record',
		   second === null ? -1 : second.length, 1);
		mo.disconnect();
	}

	/* a throwing callback must not take the next observer with it */
	{
		const host = elem();
		let reached = false;
		const bad = new MutationObserver(() => { throw new Error('boom'); });
		const good = new MutationObserver(() => { reached = true; });

		bad.observe(host, { childList: true });
		good.observe(host, { childList: true });
		const saveError = console.error;
		console.error = () => { };
		host.appendChild(elem('b'));
		await settle();
		console.error = saveError;

		ok('a throwing callback does not block the next one', reached);
		bad.disconnect();
		good.disconnect();
	}

	/* argument validation */
	{
		const mo = new MutationObserver(() => { });

		throwsType('validation: no options', () => mo.observe(elem()));
		throwsType('validation: empty options', () => mo.observe(elem(), {}));
		throwsType('validation: subtree alone',
			   () => mo.observe(elem(), { subtree: true }));
		throwsType('validation: attributeOldValue with attributes false',
			   () => mo.observe(elem(),
					    { attributes: false, attributeOldValue: true }));
		throwsType('validation: characterDataOldValue with characterData false',
			   () => mo.observe(elem(),
					    { characterData: false, characterDataOldValue: true }));
		throwsType('validation: target is not a node',
			   () => mo.observe({}, { childList: true }));
		throwsType('validation: no callback', () => new MutationObserver());
		mo.disconnect();
	}

	console.log(failed === 0 ?
		    ('mutobstest: all ' + total + ' checks passed') :
		    ('mutobstest: ' + failed + ' of ' + total + ' checks FAILED'));
	process.exit(failed === 0 ? 0 : 1);
}

main().catch((e) => {
	console.error('mutobstest: harness threw: ' + (e && e.stack ? e.stack : e));
	process.exit(1);
});
