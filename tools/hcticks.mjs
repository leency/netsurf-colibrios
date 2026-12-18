/* Highcharts' datetime-axis tick loop against the polyfill's Intl.
 *
 *   node tools/hcticks.mjs
 *
 * Highcharts 12 (speedtest.net/results, r.cdnst.net index-*.js) turns a
 * timestamp into calendar parts by formatting it with
 * Intl.DateTimeFormat('es', {weekday:'narrow', day:'numeric',
 * month:'numeric', year:'numeric', hour:'numeric', minute:'numeric',
 * second:'numeric'}) and splitting the string on ", ", " ", "/" and ":" --
 * Spanish because its narrow weekdays are seven distinct letters (DLMXJVS)
 * and its numeric date is d/m/y with a 24-hour clock. It then rebuilds the
 * timestamp with Date.UTC(parts) and walks from there to the axis max in
 * tickInterval steps (1 ms when the axis holds a single point).
 *
 * A formatter that answers in en-US order -- "W, 9/2/2026, 12:07:32 PM" --
 * hands it 9 February for 2 September: the walk starts 205 days early, in
 * 1 ms steps, and the results page sat in that loop for 129 s before the
 * JS watchdog killed it (2026-09-02). This runs the same arithmetic on the
 * host and fails if the rebuilt start is not the input. */
import fs from 'fs';
import path from 'path';
import url from 'url';
import vm from 'vm';

const here = path.dirname(url.fileURLToPath(import.meta.url));
const SRC = path.join(here, '..', 'netsurf-all-3.11', 'netsurf', 'content',
		      'handlers', 'javascript', 'duktape', 'polyfill.js');

function loadIntl() {
	const store = Object.create(null);

	Object.assign(store, {
		console, Promise, Object, Array, String, Number, Boolean, Math,
		JSON, Date, RegExp, Error, TypeError, RangeError, SyntaxError,
		Symbol, Map, Set, WeakMap, WeakSet, Function, Proxy, Reflect,
		ArrayBuffer, DataView, Uint8Array, Uint16Array, Int8Array,
		Float64Array, parseInt, parseFloat, isNaN, isFinite,
		encodeURI, decodeURI, encodeURIComponent, decodeURIComponent,
		setTimeout, clearTimeout, setInterval, clearInterval
	});
	store.location = { origin: 'https://example.test', href: 'https://example.test/' };
	store.navigator = { userAgent: 'hcticks' };
	store.performance = { now: () => 1, timeOrigin: 0 };
	const sandbox = new Proxy(store, {
		has: () => true,
		get(t, p) {
			if (p in t) return t[p];
			if (p === 'Intl' || typeof p === 'symbol') return undefined;
			const C = function () { };
			C.prototype = {};
			Object.defineProperty(C, 'name', { value: String(p) });
			t[p] = C;
			return C;
		},
		set(t, p, v) { t[p] = v; return true; },
		defineProperty(t, p, d) { Object.defineProperty(t, p, d); return true; },
		deleteProperty(t, p) { delete t[p]; return true; },
		getOwnPropertyDescriptor(t, p) { return Object.getOwnPropertyDescriptor(t, p); }
	});
	store.window = sandbox; store.self = sandbox; store.globalThis = sandbox;
	vm.runInContext(fs.readFileSync(SRC, 'utf8'), vm.createContext(sandbox),
			{ filename: 'polyfill.js' });
	return store.Intl;
}

/* Highcharts Time.toParts / makeTime (timezone 'UTC'), verbatim logic. */
function toParts(Intl, ts) {
	const s = new Intl.DateTimeFormat('es', {
		weekday: 'narrow', day: 'numeric', month: 'numeric',
		year: 'numeric', hour: 'numeric', minute: 'numeric',
		second: 'numeric', timeZone: 'UTC'
	}).format(ts);
	const [wd, day, mon, year, h, m, sec] = s.split(/(?:, | |\/|:)/g);
	return { str: s, parts: [year, mon - 1, day, h, m, sec,
		 Math.floor(Number(ts) || 0) % 1e3, 'DLMXJVS'.indexOf(wd)].map(Number) };
}

function ticks(Intl, min, max, step) {
	const { str, parts } = toParts(Intl, min);
	const [Y, M, D, h, m, s, ms] = parts;
	let t = Date.UTC(Y, M, D, h, m, s, ms), n = 0;
	const start = t;

	while (t < max && n < 1e6) { n++; t += step; }
	return { str, start, n, capped: n >= 1e6, weekday: parts[7] };
}

let fails = 0;
const ok = (name, cond, got) => {
	console.log((cond ? 'PASS ' : 'FAIL ') + name + (cond ? '' : '  got: ' + got));
	if (!cond) fails++;
};

const NAME = process.argv[2] === 'node' ? 'node ICU' : 'polyfill';
const I = process.argv[2] === 'node' ? Intl : loadIntl();

/* The one result on the page: 2026-09-02 12:07:32 local, a single point, so
 * min === max and tickInterval is 1 ms. Try several hours and a PM one. */
for (const iso of ['2026-09-02T12:07:32.000Z', '2026-09-02T15:07:32.000Z',
		   '2026-02-09T00:30:00.000Z', '2026-12-31T23:59:59.000Z']) {
	const min = Date.parse(iso);
	const r = ticks(I, min, min, 1);

	ok(`${NAME} toParts round-trips ${iso} ("${r.str}")`,
	   r.start === min && !r.capped,
	   `start=${new Date(r.start).toISOString()} n=${r.n}${r.capped ? '+' : ''}`);
	ok(`${NAME} narrow weekday is a DLMXJVS letter for ${iso}`,
	   r.weekday === new Date(min).getUTCDay(), r.weekday);
}

/* Highcharts getTimezoneOffset(): {timeZoneName:'shortOffset'} in 'en',
 * split on /(GMT|:)/, Number()ed -- "1/1/1970, GMT" must yield offset 0 and
 * "GMT+3" three hours. */
const tzs = new I.DateTimeFormat('en', { timeZoneName: 'shortOffset', timeZone: 'UTC' }).format(0);
ok(`${NAME} shortOffset in UTC ("${tzs}")`, /GMT(\+0)?$/.test(tzs), tzs);
const tz3 = new I.DateTimeFormat('en', { timeZoneName: 'shortOffset', timeZone: 'Etc/GMT-3' }).format(0);
ok(`${NAME} shortOffset in Etc/GMT-3 ("${tz3}")`, /GMT\+3$/.test(tz3), tz3);

console.log(fails ? `\n${fails} FAILED` : '\nall passed');
process.exit(fails ? 1 : 0);
