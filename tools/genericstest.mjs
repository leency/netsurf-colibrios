/*
 * generics.js under node.
 *
 * generics.js is the hidden NetSurf object the bindings reach through
 * dukky_push_generics(). It is plain ES5 in an IIFE that assigns one global,
 * so a vm sandbox with the language builtins is enough to load it and call
 * the hooks directly -- no ColibriOS, no rebuild, no boot.
 *
 * Run: node tools/genericstest.mjs
 */
import { readFileSync } from 'node:fs';
import { createContext, runInContext } from 'node:vm';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

const here = dirname(fileURLToPath(import.meta.url));
const src = readFileSync(join(here, '..', 'netsurf-all-3.11', 'netsurf',
			      'content', 'handlers', 'javascript', 'quickjs',
			      'generics.js'), 'utf8');

const sandbox = {
	console, Object, Array, String, Number, Boolean, Math, JSON, Date,
	RegExp, Error, TypeError, RangeError, Symbol, Map, Set, WeakMap,
	WeakSet, Proxy, Reflect, Promise, Function,
	isFinite, isNaN, parseInt, parseFloat
};

sandbox.globalThis = sandbox;
createContext(sandbox);
runInContext(src, sandbox);

const NetSurf = sandbox.NetSurf;
let failures = 0;

function ok(name, cond, got) {
	if (!cond) {
		failures++;
	}
	console.log((cond ? 'PASS ' : 'FAIL ') + name +
		    (cond ? '' : '  got: ' + got));
}

/* ---- consoleJson ----------------------------------------------------- *
 * The console binding used to call JSON.stringify() and slice the result to
 * 2000 characters, which builds the whole string first. Vue's dev build
 * reports a template warning with the offending component's raw props, and
 * on browserscore.dev those props are the entire feature tree behind
 * reactive proxies: 41 such warnings cost 177 seconds, the JS watchdog
 * interrupted the module mid-render, and the page came out blank. */
function testConsoleJson() {
	const cj = NetSurf.consoleJson;

	ok('consoleJson exists', typeof cj === 'function', typeof cj);
	if (typeof cj !== 'function') {
		return;
	}

	ok('a plain object round-trips',
	   cj({a: 1, b: 'two', c: true, d: null}, 3000) ===
	     '{"a":1,"b":"two","c":true,"d":null}',
	   cj({a: 1, b: 'two', c: true, d: null}, 3000));
	ok('an array round-trips', cj([1, 'a', false], 3000) === '[1,"a",false]',
	   cj([1, 'a', false], 3000));
	ok('a key JSON.stringify would drop is dropped here too',
	   cj({keep: 1, gone: undefined, fn: function () {}}, 3000) ===
	     '{"keep":1}',
	   cj({keep: 1, gone: undefined, fn: function () {}}, 3000));
	ok('toJSON is honoured (Date)',
	   cj({when: new Date(0)}, 3000) ===
	     '{"when":"1970-01-01T00:00:00.000Z"}',
	   cj({when: new Date(0)}, 3000));
	ok('NaN and Infinity are null, as in JSON',
	   cj({a: NaN, b: Infinity}, 3000) === '{"a":null,"b":null}',
	   cj({a: NaN, b: Infinity}, 3000));

	/* A getter that throws must cost the log line one key, not the line. */
	const trap = {ok: 1};

	Object.defineProperty(trap, 'boom', {
		get () { throw new Error('nope'); },
		enumerable: true
	});
	ok('a getter that throws is skipped', cj(trap, 3000) === '{"ok":1}',
	   cj(trap, 3000));

	/* The budget, and the walk that respects it. Every node points back at
	 * its parent, so JSON.stringify throws on this -- after walking it. */
	function mk(depth, parent) {
		const n = {
			id: 'feature-' + depth,
			title: 'Some title ' + depth,
			score: {passed: 1, total: 2, testTime: 0},
			children: []
		};

		n.parent = parent || null;
		if (depth > 0) {
			for (let i = 0; i < 4; i++) {
				n.children.push(mk(depth - 1, n));
			}
		}
		return n;
	}

	const big = mk(7);	/* ~21k nodes, all cyclic */
	let threw = false;

	try {
		JSON.stringify(big);
	} catch (e) {
		threw = true;
	}
	ok('the fixture is what JSON.stringify cannot do', threw, threw);

	const t0 = Date.now();
	const out = cj(big, 3000);
	const ms = Date.now() - t0;

	ok('a cyclic graph does not throw', typeof out === 'string',
	   typeof out);
	ok('the budget bounds the output', out.length <= 2000 + 20,
	   out.length);
	ok('...and bounds the WORK, not just the result', ms < 200, ms + 'ms');
	ok('the prefix is the JSON the old code would have kept',
	   out.indexOf('{"id":"feature-7","title":"Some title 7"') === 0,
	   out.slice(0, 60));
	ok('truncation says so', out.indexOf('...(truncated)') > -1,
	   out.slice(-30));

	/* The shape the console binding actually passes: consoleFormatter
	 * returns an array, so the whole call arrives as one argument. */
	const arr = ['[Vue warn]: ...', '\n', ' at <WrapIf', 'parent=', big];

	ok('the Vue array shape is bounded too',
	   cj(arr, 3000).length <= 2000 + 20, cj(arr, 3000).length);
	ok('...and keeps the message, which is what the line is for',
	   cj(arr, 3000).indexOf('"[Vue warn]: ..."') === 1,
	   cj(arr, 3000).slice(0, 40));

	/* A spent budget: the caller shares one across every argument. */
	ok('a spent budget costs one placeholder', cj(big, 0) === '[...]',
	   cj(big, 0));
	ok('a small budget is honoured', cj(big, 40).length <= 40 + 20,
	   cj(big, 40).length);
	ok('no budget at all still bounds at 2000',
	   cj(big).length <= 2000 + 20, cj(big).length);
}

testConsoleJson();

console.log(failures === 0 ? '\nall passed' : '\n' + failures + ' FAILED');
process.exit(failures === 0 ? 0 : 1);
