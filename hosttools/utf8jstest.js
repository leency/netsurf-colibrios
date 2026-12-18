/* Host harness: polyfill.js's TextEncoder/TextDecoder against Node's.
 *
 * utf8test.exe covers the C sanitiser. This covers the JS half -- which path
 * polyfill.js takes and what it does with the answer -- by running the file
 * twice over the same vectors: once with no bindings at all (the utf8Encode/
 * utf8Decode loops, which is what a host without them gets), and once with
 * __nsUtf8Encode/__nsUtf8Decode present, standing in for the C with the same
 * contract: null for a non-buffer argument and for ill-formed input under
 * `fatal`, so that the JS path takes over and raises the TypeError.
 *
 *     node utf8jstest.js
 */
const fs = require('fs');
const vm = require('vm');
const path = require('path');

const SRC = path.join(__dirname,
	'../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/polyfill.js');
const src = fs.readFileSync(SRC, 'utf8');

const nodeDec = new TextDecoder('utf-8', { ignoreBOM: true });
const nodeDecBom = new TextDecoder('utf-8');
const nodeEnc = new TextEncoder();

/* ---- the bindings, as C provides them ------------------------------- */

/* Mirrors nsk_utf8_sanitise(): one U+FFFD per ill-formed run. */
function sanitise(b) {
	const out = [];
	let i = 0, bad = 0;

	while (i < b.length) {
		const x = b[i];
		let lower = 0x80, upper = 0xBF, needed = 0, seen = 0;
		const start = i;

		if (x < 0x80) { out.push(x); i++; continue; }
		if (x >= 0xC2 && x <= 0xDF) { needed = 1; }
		else if (x >= 0xE0 && x <= 0xEF) {
			needed = 2;
			if (x === 0xE0) { lower = 0xA0; }
			else if (x === 0xED) { upper = 0x9F; }
		} else if (x >= 0xF0 && x <= 0xF4) {
			needed = 3;
			if (x === 0xF0) { lower = 0x90; }
			else if (x === 0xF4) { upper = 0x8F; }
		}
		i++;
		let ok;
		if (needed === 0) { ok = false; }
		else {
			while (seen < needed && i < b.length) {
				const cb = b[i];
				if (cb < lower || cb > upper) { break; }
				lower = 0x80; upper = 0xBF; i++; seen++;
			}
			ok = (seen === needed);
		}
		if (ok) { for (let k = start; k < i; k++) { out.push(b[k]); } }
		else { out.push(0xEF, 0xBF, 0xBD); bad++; }
	}
	return { bytes: Uint8Array.from(out), bad };
}

function bindingDecode(input, fatal) {
	let bytes;
	if (input instanceof Uint8Array) { bytes = input; }
	else if (input instanceof ArrayBuffer) { bytes = new Uint8Array(input); }
	else if (ArrayBuffer.isView(input)) {
		bytes = new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
	} else { return null; }	/* duk_get_buffer_data() answers NULL */

	const r = sanitise(bytes);
	if (r.bad !== 0 && fatal) { return null; }
	return nodeDec.decode(r.bytes);
}

function bindingEncode(str) {
	/* The C leans on the engine's own string -> UTF-8 and patches lone
	 * surrogates (WTF-8 ED A0..BF xx) to U+FFFD in place. */
	return nodeEnc.encode(String(str));
}

/* ---- sandbox -------------------------------------------------------- */

function makeSandbox(withBindings) {
	const sandbox = {};
	const win = sandbox;

	sandbox.window = win;
	sandbox.self = win;
	sandbox.console = console;
	sandbox.setTimeout = setTimeout;
	sandbox.clearTimeout = clearTimeout;
	sandbox.setInterval = setInterval;
	sandbox.clearInterval = clearInterval;
	sandbox.Promise = Promise;
	sandbox.btoa = (s) => Buffer.from(s, 'latin1').toString('base64');
	sandbox.atob = (s) => Buffer.from(s, 'base64').toString('latin1');
	/* Deliberately NOT seeding TextEncoder/TextDecoder: the point is what
	 * polyfill.js installs. */
	function stubClass() { return class { }; }
	sandbox.DOMTokenList = stubClass();
	sandbox.DOMSettableTokenList = stubClass();
	sandbox.Node = stubClass();
	sandbox.Element = stubClass();
	sandbox.HTMLElement = stubClass();
	sandbox.Document = stubClass();
	sandbox.CharacterData = stubClass();
	sandbox.DocumentFragment = stubClass();
	sandbox.Event = stubClass();
	sandbox.MouseEvent = stubClass();
	sandbox.EventTarget = stubClass();
	sandbox.CSSStyleDeclaration = undefined;
	sandbox.navigator = { userAgent: 'test', language: 'en' };
	sandbox.location = { href: 'http://example/', protocol: 'http:', host: 'example' };
	sandbox.document = null;
	sandbox.addEventListener = () => { };
	sandbox.removeEventListener = () => { };
	sandbox.getComputedStyle = () => ({});

	if (withBindings) {
		sandbox.__nsUtf8Encode = bindingEncode;
		sandbox.__nsUtf8Decode = bindingDecode;
	}

	vm.createContext(sandbox);
	vm.runInContext(src, sandbox, { filename: 'polyfill.js' });
	/* Constructors from the sandbox's own realm: a page's buffers are made
	 * by the same Uint8Array/ArrayBuffer the polyfill sees, and testing
	 * with this realm's would be testing a cross-realm path by accident. */
	sandbox.__mk = vm.runInContext(
		'({ u8: function (a) { return Uint8Array.from(a); },' +
		'   ab: function (a) { return Uint8Array.from(a).buffer; },' +
		'   dv: function (a) { return new DataView(Uint8Array.from(a).buffer); },' +
		'   view: function (a, off, len) {' +
		'       return new Uint8Array(Uint8Array.from(a).buffer, off, len); } })',
		sandbox);
	return sandbox;
}

/* ---- vectors -------------------------------------------------------- */

const lines = fs.readFileSync(path.join(__dirname, 'utf8vec.txt'), 'utf8')
	.split('\n').filter((l) => l && l[0] !== '#');
const vectors = lines.map((l) => {
	const [a, b] = l.trim().split(/\s+/);
	return {
		in: a === '-' ? Buffer.alloc(0) : Buffer.from(a, 'hex'),
		hex: a
	};
});

let failures = 0;
function fail(msg) { failures++; console.error('FAIL ' + msg); }

function run(label, withBindings) {
	const win = makeSandbox(withBindings);
	const usedBinding = withBindings && typeof win.__nsUtf8Decode === 'function';

	/* 1. decode() over every vector. */
	for (const v of vectors) {
		const bytes = win.__mk.u8(v.in);
		const want = nodeDecBom.decode(bytes);	/* strips a leading BOM */
		const got = new win.TextDecoder().decode(bytes);
		if (got !== want) {
			fail(`${label} decode ${v.hex}: want ${JSON.stringify(want)} got ${JSON.stringify(got)}`);
			if (failures > 8) { return; }
		}
	}

	/* 2. every BufferSource shape reaches the same answer. */
	{
		const bytes = Buffer.from('41c3a9e282acf09f9880', 'hex');
		const want = nodeDec.decode(bytes);
		const arr = Array.from(bytes);
		const shapes = {
			'Uint8Array': win.__mk.u8(arr),
			'ArrayBuffer': win.__mk.ab(arr),
			'DataView': win.__mk.dv(arr),
			/* A view with a non-zero byteOffset: the decode must honour
			 * it rather than reading the whole buffer. */
			'offset view': win.__mk.view([0, 0].concat(arr), 2, arr.length),
			/* And a buffer from another realm, which `instanceof
			 * ArrayBuffer` does not recognise -- a worker's, in the
			 * browser. It used to decode as the empty string. */
			'foreign ArrayBuffer': new Uint8Array(bytes).buffer,
			'foreign Uint8Array': new Uint8Array(bytes)
		};
		for (const [name, val] of Object.entries(shapes)) {
			const got = new win.TextDecoder().decode(val);
			if (got !== want) {
				fail(`${label} decode as ${name}: want ${JSON.stringify(want)} got ${JSON.stringify(got)}`);
			}
		}
		if (new win.TextDecoder().decode() !== '') {
			fail(`${label} decode() with no argument should be ''`);
		}
	}

	/* 3. fatal really does throw, and only on ill-formed input. */
	{
		let threw = false;
		try { new win.TextDecoder('utf-8', { fatal: true }).decode(Buffer.from('c3', 'hex')); }
		catch (e) { threw = (e instanceof TypeError) || /not valid UTF-8/.test(String(e)); }
		if (!threw) { fail(`${label} fatal decode of a truncated sequence did not throw`); }

		try {
			const s = new win.TextDecoder('utf-8', { fatal: true })
				.decode(Buffer.from('e282ac', 'hex'));
			if (s !== '€') { fail(`${label} fatal decode of valid input: got ${JSON.stringify(s)}`); }
		} catch (e) { fail(`${label} fatal decode of valid input threw: ${e}`); }
	}

	/* 4. BOM handling, both ways round. */
	{
		const bom = Buffer.from('efbbbf41', 'hex');
		if (new win.TextDecoder().decode(bom) !== 'A') {
			fail(`${label} BOM should be stripped by default`);
		}
		if (new win.TextDecoder('utf-8', { ignoreBOM: true }).decode(bom) !== '﻿A') {
			fail(`${label} ignoreBOM should keep it`);
		}
	}

	/* 5. encode(), including the lone surrogate the spec maps to U+FFFD. */
	{
		const cases = ['', 'A', 'héllo', '€', '😀', 'привет', '\ud83d',
			       'a\udc00b', '😀'];
		for (const s of cases) {
			const got = Buffer.from(new win.TextEncoder().encode(s));
			const want = Buffer.from(nodeEnc.encode(s));
			if (!got.equals(want)) {
				fail(`${label} encode ${JSON.stringify(s)}: want ${want.toString('hex')} got ${got.toString('hex')}`);
			}
		}
	}

	/* 6. encodeInto, into a buffer that fits and one that does not. */
	{
		const enc = new win.TextEncoder();
		let dest = new Uint8Array(8);
		let r = enc.encodeInto('héllo', dest);
		const want = nodeEnc.encode('héllo');
		if (r.written !== want.length ||
		    !Buffer.from(dest.subarray(0, r.written)).equals(Buffer.from(want))) {
			fail(`${label} encodeInto (fits): ${JSON.stringify(r)}`);
		}
		dest = new Uint8Array(3);
		r = enc.encodeInto('héllo', dest);
		if (r.written !== 3 ||
		    !Buffer.from(dest).equals(Buffer.from(want.subarray(0, 3)))) {
			fail(`${label} encodeInto (truncated): ${JSON.stringify(r)}`);
		}
	}

	/* 7. round trip: decode(encode(s)) === s for text with astral planes. */
	{
		const s = 'Ω≈ç√∫˜µ 漢字 😀 привет ' + String.fromCodePoint(0x10FFFF);
		const got = new win.TextDecoder().decode(new win.TextEncoder().encode(s));
		if (got !== s) { fail(`${label} round trip: got ${JSON.stringify(got)}`); }
	}

	console.log(`${label}: bindings ${usedBinding ? 'in use' : 'absent'}`);
}

/* ---- the streaming pair, which carries bytes over in a plain array --- */
function runStreams(label, withBindings) {
	const win = makeSandbox(withBindings);

	if (typeof win.TextDecoderStream !== 'function') {
		console.log(`${label}: no TextDecoderStream in this build, skipped`);
		return Promise.resolve();
	}

	/* A 4-byte emoji split across three chunks, so the decoder has to hold
	 * an incomplete sequence over twice. */
	const whole = Buffer.from('41f09f9880e282ac42', 'hex');
	const chunks = [whole.subarray(0, 2), whole.subarray(2, 5),
			whole.subarray(5, 9)].map((b) => new Uint8Array(b));
	const want = nodeDec.decode(whole);

	const ds = new win.TextDecoderStream();
	const writer = ds.writable.getWriter();
	const reader = ds.readable.getReader();
	let out = '';

	const pump = (async () => {
		for (;;) {
			const { value, done } = await reader.read();
			if (done) { break; }
			out += value;
		}
	})();

	return (async () => {
		for (const c of chunks) { await writer.write(c); }
		await writer.close();
		await pump;
		if (out !== want) {
			fail(`${label} TextDecoderStream: want ${JSON.stringify(want)} got ${JSON.stringify(out)}`);
		} else {
			console.log(`${label}: TextDecoderStream ok`);
		}
	})();
}

run('no-binding ', false);
run('with-binding', true);

Promise.resolve()
	.then(() => runStreams('no-binding ', false))
	.then(() => runStreams('with-binding', true))
	.then(() => {
		console.log(`utf8jstest: ${vectors.length} vectors x2, ${failures} failures`);
		process.exit(failures === 0 ? 0 : 1);
	})
	.catch((e) => { console.error(e); process.exit(2); });
