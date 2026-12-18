/* What each JS construct costs in this engine.
 *
 * Run with qjstest.exe (build-qjstest.sh). The point is not absolute numbers
 * -- the host is far faster than the guest and this harness is built -O1
 * while the port is -O2 -- but the RATIO between a construct and the plain
 * code it is sugar for. That ratio is the same on both, and it is what says
 * whether a slow page is asking the engine for something it does badly.
 *
 * Written 2026-09-04 to price Glimmer's tag-graph walk, which is where
 * discuss.codemirror.net spends 84% of a 6.3 s message-bus re-render. Read
 * the bytecode behind any surprise here with bcjs.exe (build-bcjs.sh).
 */

function best(name, fn, n, reps) {
	var lo = 1e9, r, sink = 0;

	fn(1000);			/* warm up */
	for (r = 0; r < reps; r++) {
		var t0 = Date.now();
		sink = fn(n);
		var ms = Date.now() - t0;
		if (ms < lo) lo = ms;
	}
	print('  ' + name + ': ' + lo + ' ms  (' + Math.round(lo * 1e6 / n) +
	      ' ns/iter, sink=' + sink + ')');
	return lo;
}

var N = 2000000, R = 7;
function ns(d) { return Math.round(d * 1e6 / N) + ' ns'; }

/* ---- calls ---------------------------------------------------------- */

var o = { a: 1, b: 2, c: 3, d: 4 };
var arr = [1, 2, 3];
var mx = Math.max;
function jsmax(a, b) { return a > b ? a : b; }

function baseline(n) { var s = 0, i; for (i = 0; i < n; i++) s += i & 1; return s; }
function globalMax(n) { var s = 0, i; for (i = 0; i < n; i++) s = Math.max(s, i & 1); return s; }
function localMax(n) { var s = 0, i; for (i = 0; i < n; i++) s = mx(s, i & 1); return s; }
function jsMax(n) { var s = 0, i; for (i = 0; i < n; i++) s = jsmax(s, i & 1); return s; }
function ternary(n) { var s = 0, i, v; for (i = 0; i < n; i++) { v = i & 1; s = v > s ? v : s; } return s; }

print('calls');
var e = best('baseline loop      ', baseline, N, R);
var gm = best('Math.max(a,b)      ', globalMax, N, R);
var lm = best('mx(a,b)  (hoisted) ', localMax, N, R);
var jm = best('jsmax(a,b) (JS fn) ', jsMax, N, R);
var tn = best('a>b?a:b            ', ternary, N, R);
print('  -> cfunc via global ' + ns(gm - e) + ', hoisted ' + ns(lm - e) +
      ' (global lookup ' + ns(gm - lm) + '), JS call ' + ns(jm - e) +
      ', inline ' + ns(tn - e));
print('');

/* ---- destructuring --------------------------------------------------- */

function plain1(n) { var s = 0, i; for (i = 0; i < n; i++) { var a = o.a; s += a; } return s; }
function destr1(n) { var s = 0, i; for (i = 0; i < n; i++) { let { a } = o; s += a; } return s; }
function plain3(n) { var s = 0, i; for (i = 0; i < n; i++) { var a = o.a, b = o.b, c = o.c; s += a + b + c; } return s; }
function destr3(n) { var s = 0, i; for (i = 0; i < n; i++) { let { a, b, c } = o; s += a + b + c; } return s; }
function arrdestr(n) { var s = 0, i; for (i = 0; i < n; i++) { let [a, b] = arr; s += a + b; } return s; }

print('destructuring');
var p1 = best('var a = o.a        ', plain1, N, R);
var d1 = best('let {a} = o        ', destr1, N, R);
var p3 = best('3 x var a = o.a    ', plain3, N, R);
var d3 = best('let {a,b,c} = o    ', destr3, N, R);
var ad = best('let [a,b] = arr    ', arrdestr, N, R);
print('  -> one field: plain ' + ns(p1 - e) + ' vs destructured ' + ns(d1 - e));
print('  -> three:     plain ' + ns(p3 - e) + ' vs destructured ' + ns(d3 - e));
print('  -> array destructuring ' + ns(ad - e) +
      ' (iterator protocol: object alloc, next, iterator_close)');
print('');

/* ---- iteration ------------------------------------------------------- */

var A = []; for (var k = 0; k < 1000; k++) A.push(k & 7);
var P = 2000;

function loopBest(name, fn) {
	var lo = 1e9, r, sink = 0;
	fn(A, 50);
	for (r = 0; r < R; r++) {
		var t0 = Date.now();
		sink = fn(A, P);
		var ms = Date.now() - t0;
		if (ms < lo) lo = ms;
	}
	print('  ' + name + ': ' + lo + ' ms  (' +
	      Math.round(lo * 1e6 / (P * A.length)) + ' ns/element, sink=' + sink + ')');
	return lo;
}

function hoisted(a, p) { var s = 0, i, j, L = a.length; for (j = 0; j < p; j++) for (i = 0; i < L; i++) s += a[i]; return s; }
function reread(a, p) { var s = 0, i, j; for (j = 0; j < p; j++) for (i = 0; i < a.length; i++) s += a[i]; return s; }
function forof(a, p) { var s = 0, j; for (j = 0; j < p; j++) for (let v of a) s += v; return s; }
function spread(a, p) { var s = 0, j; for (j = 0; j < p; j++) { var b = [...a]; s += b.length; } return s; }

print('iteration over a 1000-element array');
var h = loopBest('length hoisted ', hoisted);
var rr = loopBest('a.length reread', reread);
var f = loopBest('for-of         ', forof);
loopBest('[...a]         ', spread);
print('  -> a.length costs ' + Math.round((rr - h) * 1e6 / (P * A.length)) +
      ' ns/element, for-of ' + Math.round((f - h) * 1e6 / (P * A.length)) +
      ' ns/element over the ideal loop');
