/* Does the engine NAME a failed method call?
 *
 *   ./build-qjstest.sh && ./qjstest.exe nafn.js
 *
 * A bare "TypeError: undefined is not a function" out of a minified bundle is
 * worth nothing: it says a member was missing, not which one nor on what. The
 * interpreter remembers the property name a callee was fetched under and,
 * on the throw, rewrites the message as `<Receiver>.<name> is not a function`
 * and logs it as `JSNAFN named ...` (quickjs.c, js_name_not_a_function).
 *
 * The case this file exists for is a method call WITH ARGUMENTS. The callee is
 * fetched before the arguments, and each argument push is itself a
 * name-carrying fetch, so a single record was overwritten by the last argument
 * and every `o.m(a, b)` went unnamed -- which is exactly the shape that left
 * discuss.codemirror.net a blank page with `e.insertBefore(t, n)` and nothing
 * else to go on.
 *
 * Run under qjstest.exe, whose nsk_log prints with a `[log] ` prefix, so the
 * JSNAFN lines appear interleaved with the checks below. Each case prints the
 * message it caught; a PASS needs the receiver and the member both named.
 * (The harness has no console; its own output function is print().)
 */
var fails = 0;

function check(what, fn, wantMsg) {
	var msg = '(did not throw)';

	try {
		fn();
	} catch (e) {
		msg = String(e && e.message);
	}
	if (msg === wantMsg) {
		print('PASS  ' + what + '  [' + msg + ']');
	} else {
		print('FAIL  ' + what + '  [' + msg + ']  want [' +
			    wantMsg + ']');
		fails++;
	}
}

/* A DOM-ish receiver: the constructor name is what turns the message into an
 * address, and that is how a real Element reports itself. */
function Section() { }
var el = new Section();

/* 1. The regression. Two arguments, both plain locals -- the shape whose
 *    record used to be clobbered before the call could use it. */
var a = 1, b = 2;
check('two-argument method call', function () { el.insertBefore(a, b); },
      'Section.insertBefore is not a function');

/* 2. ...and the arities either side of it, so a fix aimed at two arguments
 *    cannot pass while the rest stay broken. */
check('no-argument method call', function () { el.missing(); },
      'Section.missing is not a function');
check('one-argument method call', function () { el.missing(a); },
      'Section.missing is not a function');
check('three-argument method call', function () { el.missing(a, b, a); },
      'Section.missing is not a function');

/* 3. Arguments that are themselves calls: the inner call consumes the record,
 *    so this one stays unnamed rather than being named WRONG. Guessing here
 *    would put a false address in the log, which is worse than none. */
function ok() { return 1; }
check('an argument that is a call', function () { el.missing(ok()); },
      'undefined is not a function');

/* 4. A bare call has no receiver to name, and must not invent one. The global
 *    has to EXIST and not be callable: an undefined one is a ReferenceError
 *    long before anything tries to call it. */
var notafn = 1;
check('a bare call', function () { notafn(); },
      'notafn is not a function');

/* 5. Receivers that are not objects name themselves. */
check('a string receiver', function () { 'ab'.missing(a, b); },
      '"ab".missing is not a function');
check('a number receiver', function () { (42).missing(a, b); },
      '42.missing is not a function');

/* 6. A plain object has no constructor name worth printing; `Object` is the
 *    honest answer, not a guess. */
check('a plain-object receiver', function () { ({}).missing(a, b); },
      'Object.missing is not a function');

/* 7. A computed member call carries no atom, so there is nothing to name and
 *    the message stays as the value description. */
var key = 'missing';
check('a computed member call', function () { el[key](a, b); },
      'undefined is not a function');

/* 8. A method that exists and throws from inside must keep ITS OWN error --
 *    the naming path must never rewrite an exception merely passing through. */
var thrower = {
	boom: function () { throw new TypeError('my own message'); }
};
check('a method that throws its own error',
      function () { thrower.boom(a, b); }, 'my own message');

/* 9. ...including one whose own error happens to end in "is not a function",
 *    which is what the message match would otherwise capture. */
var liar = {
	boom: function () { throw new TypeError('deeper is not a function'); }
};
check('an inner "is not a function" is not re-addressed',
      function () { liar.boom(a, b); }, 'deeper is not a function');

print(fails ? '\n' + fails + ' FAILED' : '\nall ok');
