/* Destructuring conformance, for qjstest.exe.
 *
 * Written 2026-09-04 alongside a codegen change to the `var`/`let`/`const`
 * binding-pattern path (js_parse_destructuring_element's DESTR_VAL_INIT
 * mode), which is the riskiest kind of change there is: a stack imbalance in
 * the parser miscompiles code that looks fine. So this covers every shape
 * that path can be handed, and the shapes it must NOT have changed --
 * parameters, for-of heads, catch bindings, the assignment-expression form --
 * because they share the same function.
 *
 * Prints "destructuring: N/N ok" and exits non-zero-ish (a FAIL line) on any
 * mismatch.
 */

var pass = 0, fail = 0;

function eq(what, got, want) {
	var g = JSON.stringify(got), w = JSON.stringify(want);
	if (g === w) { pass++; return; }
	fail++;
	print('FAIL ' + what + ': got ' + g + ' want ' + w);
}

function throws(what, fn, name) {
	try { fn(); } catch (e) {
		if (name === undefined || e.constructor.name === name) { pass++; return; }
		fail++; print('FAIL ' + what + ': threw ' + e.constructor.name +
			      ' want ' + name);
		return;
	}
	fail++; print('FAIL ' + what + ': did not throw');
}

/* ---- declarations: the path that changed ---------------------------- */

var src = { a: 1, b: 2, c: { d: 3, e: [4, 5] }, 'w s': 6, 7: 'seven' };

(function () { var { a } = src; eq('var {a}', a, 1); })();
(function () { let { a } = src; eq('let {a}', a, 1); })();
(function () { const { a } = src; eq('const {a}', a, 1); })();
(function () { var { a, b } = src; eq('var {a,b}', [a, b], [1, 2]); })();
(function () { var { a: x } = src; eq('rename', x, 1); })();
(function () { var { z = 9 } = src; eq('default', z, 9); })();
(function () { var { a = 9 } = src; eq('default not taken', a, 1); })();
(function () { var { c: { d } } = src; eq('nested', d, 3); })();
(function () { var { c: { e: [p, q] } } = src; eq('nested array', [p, q], [4, 5]); })();
(function () { var { 'w s': ws } = src; eq('string key', ws, 6); })();
(function () { var { 7: seven } = src; eq('numeric key', seven, 'seven'); })();
(function () { var k = 'b', { [k]: v } = src; eq('computed key', v, 2); })();
(function () { var { a, ...rest } = src; eq('object rest', rest.b, 2); })();
(function () { var { a, ...rest } = src; eq('object rest excludes', rest.a, undefined); })();

/* Several declarators in one statement, and one that follows a plain one:
 * the pattern path and the identifier path share the comma loop. */
(function () {
	var p = 0, { a } = src, q = 9;
	eq('mixed declarators', [p, a, q], [0, 1, 9]);
})();
(function () {
	var { a } = src, { b } = src;
	eq('two patterns', [a, b], [1, 2]);
})();

/* Arrays, holes, rest, and a non-array iterable. */
(function () { var [x, y] = [1, 2]; eq('var [x,y]', [x, y], [1, 2]); })();
(function () { var [, y] = [1, 2]; eq('hole', y, 2); })();
(function () { var [x, ...r] = [1, 2, 3]; eq('array rest', [x, r], [1, [2, 3]]); })();
(function () { var [x = 5] = []; eq('array default', x, 5); })();
(function () {
	var [x, y] = new Set([1, 2]);
	eq('from a Set', [x, y], [1, 2]);
})();
(function () {
	var [[a], [b]] = [[1], [2]];
	eq('nested arrays', [a, b], [1, 2]);
})();
(function () {
	var { length } = [1, 2, 3];
	eq('length off an array', length, 3);
})();

/* The initializer is an arbitrary expression, evaluated exactly once. */
(function () {
	var calls = 0;
	function make() { calls++; return { a: 1 }; }
	var { a } = make();
	eq('initializer runs once', [a, calls], [1, 1]);
})();
(function () {
	var { a } = (0, src);
	eq('comma initializer', a, 1);
})();
(function () {
	var { a } = true ? src : null;
	eq('ternary initializer', a, 1);
})();

/* Order of evaluation: the initializer, then the pattern's defaults. */
(function () {
	var order = [];
	function v(n, r) { order.push(n); return r; }
	var { x = v('def', 5) } = v('init', {});
	eq('evaluation order', [order.join(','), x], ['init,def', 5]);
})();

/* A destructuring declaration whose source is nullish must throw. */
throws('null source', function () { var { a } = null; }, 'TypeError');
throws('undefined source', function () { var { a } = undefined; }, 'TypeError');
throws('array from non-iterable', function () { var [a] = 5; }, 'TypeError');

/* TDZ still applies to let/const patterns. */
throws('let TDZ', function () {
	// eslint-disable-next-line no-use-before-define
	tdz; let { tdz } = { tdz: 1 };
}, 'ReferenceError');

/* const bindings from a pattern are still const. */
throws('const is const', function () {
	const { a } = src; a = 2;
}, 'TypeError');

/* ---- the shapes that must NOT have changed --------------------------- */

/* Function parameters (hasval: a real value on the stack). */
function pf({ a, b = 8 }) { return [a, b]; }
eq('param object', pf({ a: 1 }), [1, 8]);
function pa([x, y = 4]) { return [x, y]; }
eq('param array', pa([3]), [3, 4]);
function pd({ a } = { a: 7 }) { return a; }
eq('param whole default', pd(), 7);
eq('param whole default given', pd({ a: 1 }), 1);

/* The assignment-expression form: its VALUE is the source object. */
(function () {
	var a, b, r;
	r = ({ a, b } = src);
	eq('assignment form value', [a, b, r === src], [1, 2, true]);
})();
(function () {
	var a, r;
	r = ([a] = [11]);
	eq('array assignment form', [a, r.length], [11, 1]);
})();
(function () {
	var o = {};
	({ a: o.x } = src);
	eq('assign into a member', o.x, 1);
})();

/* for-of and for-in heads. */
(function () {
	var out = [];
	for (const { a } of [{ a: 1 }, { a: 2 }]) out.push(a);
	eq('for-of pattern', out, [1, 2]);
})();
(function () {
	var out = [];
	for (const [k, v] of [['a', 1], ['b', 2]]) out.push(k + v);
	eq('for-of array pattern', out, ['a1', 'b2']);
})();
(function () {
	var out = [];
	for (var { length } of ['ab', 'cde']) out.push(length);
	eq('for-of var pattern', out, [2, 3]);
})();

/* catch binding. */
(function () {
	try { throw { code: 42 }; } catch ({ code }) { eq('catch pattern', code, 42); }
})();

/* A pattern inside a loop body, run more than once: the label the codegen
 * emits must be reusable. */
(function () {
	var t = 0, i;
	for (i = 0; i < 3; i++) { let { a } = src; t += a; }
	eq('pattern in a loop', t, 3);
})();

/* A binding pattern in a `for` init clause: same js_parse_var path, but the
 * statement it lives in is not a declaration statement. */
(function () {
	var seen = [];
	for (let { a } = src, i = 0; i < 2; i++) seen.push(a);
	eq('for-init pattern', seen, [1, 1]);
})();
(function () {
	var seen = [];
	for (var [x, y] = [1, 2], i = 0; i < 2; i++) seen.push(x + y);
	eq('for-init array pattern', seen, [3, 3]);
})();

/* Arrow bodies and nested functions, so the change is exercised inside a
 * different function-declaration context too. */
eq('arrow param', (({ a }) => a)({ a: 5 }), 5);
(function outer() {
	function inner() { var { a } = src; return a; }
	eq('nested function', inner(), 1);
})();

print('destructuring: ' + pass + '/' + (pass + fail) + ' ok' +
      (fail ? '  (' + fail + ' FAILED)' : ''));
