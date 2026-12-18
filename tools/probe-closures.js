/*
 * F4 probe: closures made by the same function literal.
 *
 * Found while testing the typing fix: tests/typing.html registers an `input`
 * listener on a text input and on a textarea, both created by ONE factory
 * function. On the device, typing into the INPUT logged the TEXTAREA's
 * closure (its name and its empty value) every time -- as if the two
 * registrations were the same function object carrying the second call's
 * captured scope. Chrome logs each correctly.
 *
 * If `identical` is true below, evaluating a function expression twice is
 * yielding one shared closure, which would silently break every page that
 * builds handlers in a loop or a factory.
 */
(function () {
	function say(k, v) {
		try { console.log('PROBE ' + k + ' = ' + v); } catch (e) { }
	}
	function safe(k, fn) {
		try { say(k, fn()); } catch (e) { say(k, 'threw: ' + e); }
	}

	function make(tag) {
		return function () { return tag; };
	}

	var a = make('AAA');
	var b = make('BBB');

	safe('closure identity', function () {
		return 'a()=' + a() + ' b()=' + b() +
			' identical=' + (a === b);
	});

	/* The same shape as the fixture: closures held by listeners. */
	safe('listener closures', function () {
		var e1 = document.createElement('input');
		var e2 = document.createElement('textarea');
		var seen = [];

		function watch(el, name) {
			el.addEventListener('probe-ev', function () {
				seen.push(name + ':' + typeof el.value);
			});
		}
		watch(e1, 'one');
		watch(e2, 'two');

		e1.dispatchEvent(new Event('probe-ev'));
		e2.dispatchEvent(new Event('probe-ev'));

		return 'fired=[' + seen.join(', ') + '] (want one, two)';
	});

	/* Loop-captured variables, the other classic. */
	safe('loop capture', function () {
		var fns = [], i;
		for (i = 0; i < 3; i++) {
			(function (n) {
				fns.push(function () { return n; });
			})(i);
		}
		return fns[0]() + ',' + fns[1]() + ',' + fns[2]() +
			' (want 0,1,2)';
	});
})();
