/* Run polyfill.js on the HOST and assert what it defines.
 *
 *   node tools/polyfilltest.mjs
 *
 * polyfill.js is 14k lines of plain ES5 that only wants a `global` to hang
 * things off, so node can run the whole file -- no ColibriOS, no rebuild,
 * no boot. Two things make that work:
 *
 *  - the sandbox is a Proxy whose `get` fabricates an empty class for any
 *    name it does not know, so the DOM globals the file touches unguarded
 *    (DOMTokenList, CSSStyleDeclaration, Element, ...) do not stop it; and
 *  - ABSENT lists the globals that must NOT be fabricated, because the
 *    point is to exercise the polyfill's own implementation of them. Node
 *    has real Streams and a real TextEncoder; leave them visible and the
 *    file's `if (!global.X)` guards skip exactly the code under test, which
 *    then passes for the wrong reason.
 *
 * The file is wrapped in `try { ... } catch (e) { }`, so a failure inside
 * it is silent: check what came out, never that nothing threw.
 */
import fs from 'fs';
import path from 'path';
import url from 'url';
import vm from 'vm';
import zlib from 'zlib';

const here = path.dirname(url.fileURLToPath(import.meta.url));
const SRC = path.join(here, '..', 'netsurf-all-3.11', 'netsurf', 'content',
		      'handlers', 'javascript', 'quickjs', 'polyfill.js');

const ABSENT = new Set([
	'AbortController', 'AbortSignal',
	'BroadcastChannel', 'ByteLengthQueuingStrategy', 'Cache',
	'CacheStorage', 'caches',
	'CompressionStream', 'CountQueuingStrategy', 'DecompressionStream',
	'DOMException', 'DOMMatrix', 'DOMMatrixReadOnly', 'DOMPoint',
	'FontFace',
	'Lock', 'LockManager',
	'Headers', 'MessageChannel', 'MessagePort', 'NodeFilter',
	'Performance',
	'NodeIterator', 'ReadableStream',
	'ReadableStreamDefaultController', 'ReadableStreamDefaultReader',
	'Request', 'Response',
	'TextDecoder', 'TextDecoderStream', 'TextEncoder', 'TextEncoderStream',
	'TransformStream', 'TreeWalker',
	'WritableStream', 'WritableStreamDefaultController',
	'WritableStreamDefaultWriter',
	/* The native traversal helper. Fabricated, it is a function that
	 * answers undefined, so NodeIterator silently stops after its first
	 * node -- the exact "passes against node's implementation instead of
	 * ours" trap this set exists for, from the other direction. */
	'__nsFollowing',
	/* The native UTF-8 encoder. Fabricated, TextEncoder.encode() would
	 * answer undefined instead of falling back to the JS codec. */
	'__nsUtf8Encode'
]);

/* extraAbsent hides globals node supplies that a particular test wants the
 * polyfill's own implementation of. Blob is the one that matters: the Worker
 * tests build their worker out of node's Blob, while the Response-body tests
 * are about BlobImpl, the string-backed Blob the port actually ships. The two
 * cannot share one sandbox, so the caller picks. */
/* polyfill.js replaces Number.prototype.toLocaleString, and this harness
 * hands the sandbox node's own Number -- so the patch lands on the realm the
 * assertions run in too. Keep the native method to compare against. */
const nativeToLocaleString = Number.prototype.toLocaleString;

function loadPolyfill(extraAbsent, extraStore, opts) {
	const absent = new Set(ABSENT);

	for (const name of (extraAbsent || [])) absent.add(name);

	const store = Object.create(null);

	Object.assign(store, {
		console, Promise, Object, Array, String, Number, Boolean, Math,
		JSON, Date, RegExp, Error, TypeError, RangeError, SyntaxError,
		Symbol, Map,
		Set, WeakMap, WeakSet, Function, Proxy, Reflect, ArrayBuffer,
		DataView, Uint8Array, Uint16Array, Int8Array, Float64Array,
		parseInt, parseFloat, isNaN, isFinite,
		encodeURI, decodeURI, encodeURIComponent, decodeURIComponent,
		setTimeout, clearTimeout, setInterval, clearInterval
	});
	store.location = {
		origin: 'https://example.test', protocol: 'https:',
		host: 'example.test', href: 'https://example.test/'
	};
	store.navigator = { userAgent: 'polyfilltest' };

	/* A stand-in for the binding's HTMLInputElement. The ValidityState
	 * section wraps whatever native `validity` accessor it finds on the
	 * control prototypes, and what makes the wrap worth having is that the
	 * native one recomputes -- so this one does too. */
	function FakeInput() { this.value = ''; this.required = true; }
	Object.defineProperty(FakeInput.prototype, 'validity', {
		get() {
			const missing = this.required && this.value === '';
			return {
				valueMissing: missing, typeMismatch: false,
				patternMismatch: false, tooLong: false, tooShort: false,
				rangeUnderflow: false, rangeOverflow: false,
				stepMismatch: false, badInput: false, customError: false,
				valid: !missing
			};
		},
		enumerable: true, configurable: true
	});
	store.HTMLInputElement = FakeInput;

	/* What duktape publishes: the instance, with now() and timeOrigin on
	 * it, and no Performance interface object anywhere. */
	store.performance = { now: () => 123, timeOrigin: 0 };

	/* node's real WebCrypto. Without it in the store the sandbox Proxy
	 * fabricates an empty class for `crypto`, and the worker tests below --
	 * which are ABOUT crypto.subtle being reachable from a worker -- would
	 * pass or fail depending on which side of the vm boundary asked. */
	store.crypto = globalThis.crypto;

	/* Stand-ins for the binding's Element and HTMLElement. Only
	 * HTMLElement carries `dataset`, and its getter does not care what
	 * kind of element it is handed -- which is the arrangement the SVG
	 * dataset section exists to exploit. */
	function FakeElement() { this.attrs = {}; }
	FakeElement.prototype.getAttribute = function (n) {
		return Object.prototype.hasOwnProperty.call(this.attrs, n)
			? this.attrs[n] : null;
	};
	FakeElement.prototype.setAttribute = function (n, v) {
		this.attrs[n] = String(v);
	};
	function FakeHTMLElement() { FakeElement.call(this); }
	FakeHTMLElement.prototype = Object.create(FakeElement.prototype);
	Object.defineProperty(FakeHTMLElement.prototype, 'dataset', {
		get() {
			if (!this._ds) {
				const el = this;
				this._ds = {
					get foo() { return el.getAttribute('data-foo'); }
				};
			}
			return this._ds;
		},
		enumerable: true, configurable: true
	});
	store.Element = FakeElement;
	store.HTMLElement = FakeHTMLElement;

	/* The two arms of the SVG method install, both of them real.
	 *
	 * dukky_create_heap wraps every SVG-namespace element with a prototype
	 * of its own and Window.bnd hands it over as __nsSvgProto(); the
	 * polyfill makes that SVGElement.prototype and defines getBBox() there
	 * as an ordinary method. Where the prototype table has no SVGElement,
	 * __nsSvgProto() is undefined and the polyfill falls back to
	 * accessors on Element.prototype that answer only in the SVG
	 * namespace. Default here is the fallback (which is what the
	 * createSVGRect and viewBox tests below exercise); opts.svgProto asks
	 * for the guest's usual shape instead.
	 *
	 * SVGElement has to be kept out of the sandbox's fabricator for that:
	 * a fabricated one is truthy, so the shim is never installed, and the
	 * methods land on a prototype no element in the tree inherits from --
	 * a configuration the guest never has. */
	if (opts && opts.svgProto) {
		const svgProto = Object.create(FakeElement.prototype);

		absent.add('SVGElement');
		store.__nsSvgProto = () => svgProto;
	}

	/* What nsk_zlib.c parks on the global: two whole-buffer codecs over
	 * the three formats the Compression Streams API names. node's zlib is
	 * the same library the port links, so this stands in exactly. */
	const zlibCodecs = {
		'gzip': [zlib.gzipSync, zlib.gunzipSync],
		'deflate': [zlib.deflateSync, zlib.inflateSync],
		'deflate-raw': [zlib.deflateRawSync, zlib.inflateRawSync]
	};
	const zlibWrap = (which) => (bytes, format) => {
		const codec = zlibCodecs[format];

		if (codec === undefined) {
			throw new TypeError('Unsupported compression format');
		}
		return new Uint8Array(codec[which](Buffer.from(
			bytes.buffer || bytes, bytes.byteOffset || 0,
			bytes.byteLength ?? bytes.length)));
	};
	store.__nsk_zlib = { deflate: zlibWrap(0), inflate: zlibWrap(1) };

	const sandbox = new Proxy(store, {
		has: () => true,
		get(t, p) {
			if (p in t) return t[p];
			if (absent.has(p) || typeof p === 'symbol') return undefined;
			const C = function () { };
			C.prototype = {};
			Object.defineProperty(C, 'name', { value: String(p) });
			t[p] = C;
			return C;
		},
		set(t, p, v) { t[p] = v; return true; },
		defineProperty(t, p, d) { Object.defineProperty(t, p, d); return true; },
		deleteProperty(t, p) { delete t[p]; return true; },
		getOwnPropertyDescriptor(t, p) {
			return Object.getOwnPropertyDescriptor(t, p);
		}
	});

	Object.assign(store, extraStore || {});

	store.window = sandbox;
	store.self = sandbox;
	store.globalThis = sandbox;

	const ctx = vm.createContext(sandbox);
	vm.runInContext(fs.readFileSync((opts && opts.src) || SRC, 'utf8'), ctx,
			{ filename: 'polyfill.js' });
	return store;
}

let fails = 0;

function ok(name, cond, got) {
	console.log((cond ? 'PASS ' : 'FAIL ') + name +
		    (cond ? '' : '  got: ' + got));
	if (!cond) fails++;
}

async function drain(rs) {
	const reader = rs.getReader();
	const out = [];

	for (;;) {
		const { value, done } = await reader.read();
		if (done) break;
		out.push(value);
	}
	return out;
}

/* Write every chunk into a transform stream and collect what comes out. */
async function pump(stream, chunks) {
	const writer = stream.writable.getWriter();
	const read = drain(stream.readable);

	for (const c of chunks) await writer.write(c);
	await writer.close();
	return read;
}

const bytes = (parts) => Buffer.concat(parts.map((u) => Buffer.from(u)));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function testEncodingStreams(G) {
	const TEXT = 'héllo — 😀 ok';

	ok('TextEncoderStream defined', typeof G.TextEncoderStream === 'function',
	   typeof G.TextEncoderStream);
	ok('TextDecoderStream defined', typeof G.TextDecoderStream === 'function',
	   typeof G.TextDecoderStream);

	{
		const es = new G.TextEncoderStream();
		ok('encoder .encoding', es.encoding === 'utf-8', es.encoding);

		/* The split falls between the two halves of the astral pair. */
		const cut = TEXT.indexOf('😀') + 1;
		const got = bytes(await pump(es, [TEXT.slice(0, cut),
						  TEXT.slice(cut)]));

		ok('encode across a split surrogate pair',
		   got.equals(Buffer.from(TEXT, 'utf8')), got.toString('hex'));
	}

	{
		const got = bytes(await pump(new G.TextEncoderStream(), ['a\uD83D']));

		ok('encode: unpaired surrogate at end of stream is U+FFFD',
		   got.equals(Buffer.from('a�', 'utf8')), got.toString('hex'));
	}

	{
		const ds = new G.TextDecoderStream();
		ok('decoder .encoding', ds.encoding === 'utf-8', ds.encoding);

		const chunks = [...Buffer.from(TEXT, 'utf8')]
			.map((b) => new Uint8Array([b]));
		const out = (await pump(ds, chunks)).join('');

		ok('decode one byte per chunk', out === TEXT, JSON.stringify(out));
	}

	{
		/* A BOM at the head of the stream goes; a U+FEFF that merely
		 * happens to start a later chunk stays. */
		const body = 'x﻿y';
		const buf = Buffer.concat([Buffer.from('﻿', 'utf8'),
					   Buffer.from(body, 'utf8')]);
		const out = (await pump(new G.TextDecoderStream(), [
			new Uint8Array(buf.subarray(0, 3)),
			new Uint8Array(buf.subarray(3))
		])).join('');

		ok('decode strips the BOM once, not per chunk', out === body,
		   JSON.stringify(out));
	}

	{
		const out = (await pump(new G.TextDecoderStream(),
				        [new Uint8Array([0x61, 0xE2, 0x82])])).join('');

		ok('decode: truncated sequence at end of stream is U+FFFD',
		   out === 'a�', JSON.stringify(out));
	}

	{
		const es = new G.TextEncoderStream();
		const writer = es.writable.getWriter();
		const read = drain(es.readable.pipeThrough(new G.TextDecoderStream()));

		await writer.write(TEXT);
		await writer.close();
		const out = (await read).join('');

		ok('encoder pipeThrough decoder round-trips', out === TEXT,
		   JSON.stringify(out));
	}
}

async function testCompressionStreams(G) {
	const TEXT = 'the quick brown fox '.repeat(200);
	const raw = Buffer.from(TEXT, 'utf8');

	ok('CompressionStream defined',
	   typeof G.CompressionStream === 'function', typeof G.CompressionStream);
	ok('DecompressionStream defined',
	   typeof G.DecompressionStream === 'function',
	   typeof G.DecompressionStream);
	ok('the native helper is off the global',
	   G.__nsk_zlib === undefined, typeof G.__nsk_zlib);

	for (const format of ['gzip', 'deflate', 'deflate-raw']) {
		/* Fed in two chunks, so the accumulate-then-flush path is the
		 * one under test rather than a single-chunk shortcut. */
		const cut = Math.floor(raw.length / 3);
		const packed = bytes(await pump(new G.CompressionStream(format),
						[new Uint8Array(raw.subarray(0, cut)),
						 new Uint8Array(raw.subarray(cut))]));

		ok(format + ': compresses to something smaller',
		   packed.length > 0 && packed.length < raw.length, packed.length);

		const back = bytes(await pump(new G.DecompressionStream(format),
					      [new Uint8Array(packed)]));

		ok(format + ': round-trips', back.equals(raw),
		   back.length + ' bytes');
	}

	/* A page decompressing a corrupt payload must see the read() reject,
	 * not a silently short stream. */
	let threw = false;
	try {
		await pump(new G.DecompressionStream('gzip'),
			   [new Uint8Array([1, 2, 3, 4, 5, 6, 7, 8])]);
	} catch (e) {
		threw = true;
	}
	ok('corrupt input errors the stream', threw, threw);

	let badFormat = false;
	try {
		new G.DecompressionStream('lzma');
	} catch (e) {
		badFormat = e instanceof TypeError;
	}
	ok('an unknown format is a TypeError', badFormat, badFormat);
}

/* IndexedDB over localStorage: values survive with their types, a stored
 * value does not follow the caller's object, a database written by the
 * previous (whole-graph, idb:2) layout still opens, and commits no longer
 * re-encode records nobody touched. Set POLYFILL_HEAD to a copy of the
 * previous polyfill.js to also load that and time both. */
const IDB_ABSENT = ['indexedDB', 'IDBFactory', 'IDBKeyRange', 'IDBRequest',
	'IDBOpenDBRequest', 'IDBDatabase', 'IDBTransaction', 'IDBObjectStore',
	'IDBIndex', 'IDBCursor', 'IDBCursorWithValue', 'structuredClone',
	'localStorage'];

function memStorage(map) {
	return {
		getItem: (k) => (map.has(k) ? map.get(k) : null),
		setItem: (k, v) => { map.set(k, String(v)); },
		removeItem: (k) => { map.delete(k); },
		key: (i) => Array.from(map.keys())[i] ?? null,
		get length() { return map.size; }
	};
}

function idbSandbox(map, src) {
	/* The IDB codec reaches for these through `global`; the harness store
	 * does not carry them, and fabricated stand-ins would fail the
	 * round trip for reasons that are the sandbox's, not the polyfill's. */
	return loadPolyfill(IDB_ABSENT, {
		localStorage: memStorage(map), BigInt, btoa, atob, Int16Array,
		Uint32Array, Int32Array, Float32Array, Uint8ClampedArray
	}, src ? { src } : undefined);
}

function reqP(req) {
	return new Promise((res, rej) => {
		req.onsuccess = () => res(req.result);
		req.onerror = () => rej(req.error);
	});
}

function txP(tx) {
	return new Promise((res, rej) => {
		tx.oncomplete = () => res();
		tx.onabort = () => rej(tx.error || new Error('abort'));
		tx.onerror = () => {};
	});
}

async function openDB(G, name, version, upgrade) {
	const req = G.indexedDB.open(name, version);
	req.onupgradeneeded = (e) => upgrade && upgrade(req.result, e);
	return reqP(req);
}

function bigState(n, salt) {
	const users = [];
	for (let i = 0; i < n; i++) {
		users.push({ id: i, name: 'user' + i + '-' + salt, flags: [1, 2, 3],
			     seen: new Date(1700000000000 + i), bio: 'x'.repeat(40) });
	}
	return { users, salt };
}

async function testIndexedDB() {
	const map = new Map();
	const G = idbSandbox(map);

	ok('indexedDB defined', typeof G.indexedDB === 'object' && G.indexedDB,
	   typeof G.indexedDB);
	if (!G.indexedDB) { return; }

	const db = await openDB(G, 'tt', 1, (d) => {
		d.createObjectStore('kv');
		const o = d.createObjectStore('objs', { keyPath: 'id', autoIncrement: true });
		o.createIndex('name', 'name', { unique: true });
		d.createObjectStore('inline', { keyPath: 'k' });
	});

	/* Types, cycles and isolation from the caller's object. */
	const val = { when: new Date(5), m: new Map([['a', 1]]), s: new Set([2]),
		      bytes: new Uint8Array([1, 2, 3]), big: 10n, u: undefined,
		      nested: { list: [1, 'two'] } };
	val.self = val;
	let tx = db.transaction(['kv', 'objs', 'inline'], 'readwrite');
	const kv = tx.objectStore('kv');
	kv.put(val, 'v');
	kv.put(bigState(50, 'a'), 'state');
	const auto = { name: 'alice' };
	const autoKey = reqP(tx.objectStore('objs').add(auto));
	tx.objectStore('inline').put({ k: 'x', n: 1 });
	val.nested.list.push('mutated-after-put');
	auto.name = 'changed-after-add';
	await txP(tx);
	const ak = await autoKey;

	tx = db.transaction(['kv', 'objs', 'inline'], 'readonly');
	const got = await reqP(tx.objectStore('kv').get('v'));
	ok('Date survives', got && got.when instanceof Date && got.when.getTime() === 5,
	   got && got.when);
	ok('Map and Set survive', got && got.m.get('a') === 1 && got.s.has(2), 'lost');
	ok('Uint8Array survives', got && got.bytes instanceof Uint8Array &&
		got.bytes.join() === '1,2,3', got && got.bytes);
	ok('bigint and undefined survive', got && got.big === 10n && 'u' in got &&
		got.u === undefined, 'lost');
	ok('a cycle comes back a cycle', got && got.self === got, 'not cyclic');
	ok('stored value does not follow a later mutation',
	   got && got.nested.list.length === 2, got && got.nested.list);
	const gotAuto = await reqP(tx.objectStore('objs').get(ak));
	ok('autoIncrement key written into the stored copy',
	   gotAuto && gotAuto.id === ak && gotAuto.name === 'alice', gotAuto);
	ok('...and not into the caller\'s object', !('id' in auto), auto);
	ok('inline keyPath record found',
	   (await reqP(tx.objectStore('inline').get('x')))?.n === 1, 'missing');
	await txP(tx);

	/* A function in a value is a DataCloneError, as the clone raised. */
	tx = db.transaction(['kv'], 'readwrite');
	let cloneErr = null;
	try { await reqP(tx.objectStore('kv').put({ f() {} }, 'bad')); }
	catch (e) { cloneErr = e; }
	ok('function in a value is DataCloneError',
	   cloneErr && cloneErr.name === 'DataCloneError', cloneErr);
	/* Thrown from put() itself: nothing was queued, so this transaction
	 * never completes and is not waited for. */

	/* A unique index still refuses a duplicate. */
	tx = db.transaction(['objs'], 'readwrite');
	/* A failed request aborts the transaction on the spot, so listen for
	 * that before waiting on the request. */
	const dupDone = txP(tx).catch(() => {});
	let dup = null;
	try { await reqP(tx.objectStore('objs').add({ name: 'alice' })); }
	catch (e) { dup = e; }
	ok('unique index refuses a duplicate', dup && dup.name === 'ConstraintError', dup);
	await dupDone;

	/* Abort rolls back. */
	tx = db.transaction(['kv'], 'readwrite');
	const abortDone = txP(tx).catch(() => {});
	tx.objectStore('kv').put('temp', 'rollback');
	tx.abort();
	await abortDone;
	tx = db.transaction(['kv'], 'readonly');
	ok('abort rolls a put back',
	   (await reqP(tx.objectStore('kv').get('rollback'))) === undefined, 'kept');
	await txP(tx);

	/* Rewriting one record leaves the other's stored text as it was. */
	const before = map.get('__nsidb__:tt');
	ok('stored as idb:3', typeof before === 'string' && before.startsWith('{"idb":3'),
	   before && before.slice(0, 20));
	tx = db.transaction(['kv'], 'readwrite');
	tx.objectStore('kv').put(bigState(50, 'b'), 'state');
	await txP(tx);
	const after = map.get('__nsidb__:tt');
	const vText = (s) => { const d = JSON.parse(s); return JSON.stringify(d.stores.kv.records.find((r) => r[0].v === 'v')[1]); };
	ok('an untouched record keeps its stored text', vText(before) === vText(after), 'changed');

	/* A cursor walks every record, values included. */
	tx = db.transaction(['kv'], 'readonly');
	const seen = [];
	await new Promise((res) => {
		const r = tx.objectStore('kv').openCursor();
		r.onsuccess = () => {
			const c = r.result;
			if (!c) { res(); return; }
			seen.push(c.key + ':' + typeof c.value);
			c.continue();
		};
	});
	ok('cursor sees keys and values', seen.join() === 'state:object,v:object',
	   seen.join());

	/* Reopened from storage in a fresh sandbox: everything comes back. */
	const G2 = idbSandbox(map);
	const db2 = await openDB(G2, 'tt');
	tx = db2.transaction(['kv', 'objs'], 'readonly');
	const re = await reqP(tx.objectStore('kv').get('v'));
	const st = await reqP(tx.objectStore('kv').get('state'));
	ok('reopened: cycle, Map and bytes intact', re && re.self === re &&
		re.m.get('a') === 1 && re.bytes[2] === 3, 'lost');
	ok('reopened: rewritten record has the new value',
	   st && st.salt === 'b' && st.users.length === 50, st && st.salt);
	ok('reopened: autoIncrement continues',
	   (await reqP(tx.objectStore('objs').count())) === 1, 'count');

	/* A database written by the previous layout still opens. */
	const head = process.env.POLYFILL_HEAD;
	if (head) {
		const legacy = new Map();
		const H = idbSandbox(legacy, head);
		const hdb = await openDB(H, 'old', 1, (d) => d.createObjectStore('kv'));
		let htx = hdb.transaction(['kv'], 'readwrite');
		const lv = { when: new Date(7), list: [1, 2] };
		lv.me = lv;
		htx.objectStore('kv').put(lv, 'k');
		await txP(htx);
		ok('previous build wrote idb:2', legacy.get('__nsidb__:old').includes('"idb":2'),
		   legacy.get('__nsidb__:old').slice(0, 30));
		const N = idbSandbox(legacy);
		const ndb = await openDB(N, 'old');
		let ntx = ndb.transaction(['kv'], 'readwrite');
		const lg = await reqP(ntx.objectStore('kv').get('k'));
		ok('idb:2 database opens', lg && lg.when.getTime() === 7 && lg.me === lg, lg);
		ntx.objectStore('kv').put('added', 'k2');
		await txP(ntx);
		const N2 = idbSandbox(legacy);
		const n2 = await openDB(N2, 'old');
		ntx = n2.transaction(['kv'], 'readonly');
		ok('...and is rewritten as idb:3 with both records',
		   legacy.get('__nsidb__:old').startsWith('{"idb":3') &&
			(await reqP(ntx.objectStore('kv').get('k2'))) === 'added' &&
			(await reqP(ntx.objectStore('kv').get('k'))).me !== undefined,
		   legacy.get('__nsidb__:old').slice(0, 30));

		/* The shape that was slow: a big state object rewritten every
		 * commit beside records nobody touches. */
		const bench = async (src) => {
			const B = idbSandbox(new Map(), src);
			const bdb = await openDB(B, 'bench', 1, (d) => d.createObjectStore('kv'));
			let btx = bdb.transaction(['kv'], 'readwrite');
			for (let i = 0; i < 20; i++) {
				btx.objectStore('kv').put(bigState(300, 'seed' + i), 'r' + i);
			}
			await txP(btx);
			const t0 = Date.now();
			for (let i = 0; i < 25; i++) {
				btx = bdb.transaction(['kv'], 'readwrite');
				btx.objectStore('kv').put(bigState(2000, 'it' + i), 'state');
				await txP(btx);
			}
			return Date.now() - t0;
		};
		const oldMs = await bench(head);
		const newMs = await bench(undefined);
		console.log(`  idb bench: 25 commits of a 2000-user state beside 20 ` +
			    `records: previous ${oldMs} ms, now ${newMs} ms`);
		ok('commits are faster than the previous layout', newMs < oldMs,
		   `${newMs} >= ${oldMs}`);
	}
}

async function testCacheStorage(G) {
	ok('caches defined', typeof G.caches === 'object' && G.caches !== null,
	   typeof G.caches);
	ok('CacheStorage defined', typeof G.CacheStorage === 'function',
	   typeof G.CacheStorage);

	/* The whole shape Telegram Web K uses as its media store. */
	const c = await G.caches.open('media');
	ok('open returns the same cache twice',
	   (await G.caches.open('media')) === c, 'different objects');

	await c.put('/thumb-1', new G.Response('bytes-one'));
	await c.put('/thumb-2', new G.Response('bytes-two'));

	const hit = await c.match('/thumb-1');
	ok('match returns the stored response',
	   hit !== undefined && (await hit.text()) === 'bytes-one', hit);
	ok('a miss is undefined', (await c.match('/nope')) === undefined,
	   await c.match('/nope'));

	const keys = await c.keys();
	ok('keys are Requests in insertion order',
	   keys.length === 2 && keys.every((k) => typeof k.url === 'string') &&
		keys[0].url.endsWith('/thumb-1') &&
		keys[1].url.endsWith('/thumb-2'),
	   JSON.stringify(keys.map((k) => k.url)));

	ok('delete reports what it removed',
	   (await c.delete('/thumb-1')) === true &&
		(await c.delete('/thumb-1')) === false, 'wrong');
	ok('a deleted entry is gone', (await c.match('/thumb-1')) === undefined,
	   await c.match('/thumb-1'));

	/* "__proto__" is a legal cache key and must not reach the prototype. */
	await c.put('__proto__', new G.Response('poison'));
	ok('a __proto__ key is data, not a prototype',
	   (await (await c.match('__proto__')).text()) === 'poison' &&
		Object.getPrototypeOf({}) === Object.prototype, 'clobbered');

	ok('caches.keys lists open caches',
	   (await G.caches.keys()).indexOf('media') >= 0,
	   JSON.stringify(await G.caches.keys()));
	ok('caches.match searches every cache',
	   (await (await G.caches.match('/thumb-2')).text()) === 'bytes-two',
	   'missed');
	ok('caches.delete removes the cache',
	   (await G.caches.delete('media')) === true &&
		(await G.caches.has('media')) === false, 'still there');
}

async function testResponseBinary(G) {	/* G here is the Blob-absent sandbox */
	const blob = await new G.Response('hello').blob();

	ok('Response.blob() gives a Blob',
	   blob !== undefined && typeof blob.size === 'number', typeof blob);
	ok('the Blob carries the body', (await blob.text()) === 'hello',
	   await blob.text());

	/* String(body) turned these into "[object Blob]" and "104,105". */
	const fromBlob = new G.Response(new G.Blob(['hi there']));
	ok('a Blob body survives construction',
	   (await fromBlob.text()) === 'hi there', await fromBlob.text());

	const fromBytes = new G.Response(new Uint8Array([104, 105]));
	ok('a typed-array body survives construction',
	   (await fromBytes.text()) === 'hi', await fromBytes.text());
}

/* ---- CSS.supports ------------------------------------------------------
 *
 * The polyfill answers this by ASKING THE ENGINE: it sets the declaration on
 * a throwaway element and reads it back, so there is no table of supported
 * properties to keep in step. That makes the sandbox's job here narrow --
 * stand in for `element.style` the way the binding's gate behaves -- and it
 * makes the interesting part the CONDITION PARSER around it, which is all
 * JavaScript and all testable from node.
 *
 * The thing that broke discuss.codemirror.net was the one-argument form.
 * CSSOM says `CSS.supports(text)` is a <supports-condition> OR, failing that,
 * a bare <declaration>; the polyfill only knew the condition, so
 * `CSS.supports("aspect-ratio: 1")` -- no parentheses, which is the spelling
 * every feature test in the wild uses -- threw out of the parser and reported
 * false for EVERY property. Discourse's browser-detect.js asks exactly that,
 * decided the browser was unsupported and served its crawler HTML.
 *
 * The declaration answers below mirror what libcss really says; the sheet-
 * level side of the same question is asserted against libcss itself in
 * hosttools/supptest.c, and the whole gate is re-run in the real engine by
 * tests/csssupports.html.
 */
function cssSandbox() {
	/* What the binding's kos_style_valid() accepts, in miniature: a
	 * declaration is stored only if the engine would apply it. */
	const ACCEPTED = new Set([
		'aspect-ratio:1', 'aspect-ratio:1/1', 'aspect-ratio:auto',
		'color:hsl(from white h s l)', 'color:red',
		'display:grid', 'display:block', 'width:1px',
		/* kos_style_subgrid(): libcss has no `subgrid` value, but the
		 * --ns-subgrid-* carrier means the declaration IS applied. */
		'grid-template-rows:subgrid', 'grid-template-columns:subgrid',
		/* Custom properties have no grammar to fail. */
		'--anything:whatever'
	]);

	function makeStyle() {
		const store = Object.create(null);

		return {
			setProperty(n, v) {
				const key = String(n).trim().toLowerCase() +
					':' + String(v).trim().toLowerCase();

				if (ACCEPTED.has(key)) store[n] = v;
			},
			getPropertyValue(n) {
				return store[n] === undefined ? '' : store[n];
			}
		};
	}

	return {
		createElement() {
			return {
				style: makeStyle(),
				/* The selector engine: understood or thrown. */
				querySelector(sel) {
					if (/:frobnicate|::-webkit-/.test(sel)) {
						throw new Error('bad selector');
					}
					return null;
				}
			};
		}
	};
}

function testCssSupports() {
	const G = loadPolyfill(undefined, { document: cssSandbox() });
	const sup = G.CSS.supports;

	function yes(text, why) {
		ok('supports(' + JSON.stringify(text) + ') -- ' + why,
		   sup(text) === true, sup(text));
	}
	function no(text, why) {
		ok('supports(' + JSON.stringify(text) + ') -- ' + why,
		   sup(text) === false, sup(text));
	}

	ok('CSS.supports exists', typeof sup === 'function', typeof sup);

	/* 1. The regression: a bare declaration, no parentheses. Every one of
	 * these answered false before, whatever the property. */
	yes('aspect-ratio: 1', 'the Discourse probe, verbatim');
	yes('display: grid', 'a declaration the engine applies');
	yes('DISPLAY : GRID', 'name and value are case-insensitive');
	yes('  width: 1px  ', 'leading and trailing space');
	no('display: nonsense', 'a known property with a bad value');
	no('frobnicate: 1', 'an unknown property');
	no('display', 'no colon at all is not a declaration');
	no('', 'the empty string');
	no('garbage', 'a bare identifier');

	/* 2. ...without breaking the condition form, which is what the
	 * one-argument entry point tries FIRST. */
	yes('(display: grid)', 'the parenthesised form still works');
	no('(frobnicate: 1)', 'a false condition is still false');
	yes('(display: grid) and (width: 1px)', 'and');
	no('(display: grid) and (frobnicate: 1)', 'and, one false');
	yes('(frobnicate: 1) or (display: grid)', 'or');
	yes('not (frobnicate: 1)', 'not, over a false');

	/* 3. A colon INSIDE parentheses does not make a condition into a
	 * declaration: `not (display: grid)` is a condition that answers
	 * false, and must not be re-read as a property called "not (display"
	 * -- which is what a naive "split on the first colon" fallback does. */
	no('not (display: grid)', 'a false condition is not retried as a decl');
	no('(display: grid) and (frobnicate: 1)',
	   'a false and-condition is not retried either');

	/* 4. selector(), still answered by the selector engine. */
	yes('selector(a:hover)', 'a selector the engine parses');
	no('selector(a:frobnicate)', 'a selector it rejects');

	/* 5. The two-argument form, which was never broken -- asserted so a
	 * shared code path cannot regress it silently. */
	ok('supports("display", "grid")', sup('display', 'grid') === true,
	   sup('display', 'grid'));
	ok('supports("display", "nonsense")',
	   sup('display', 'nonsense') === false, sup('display', 'nonsense'));

	/* 6. Discourse's gate, in full and in order (browser-detect-*.js).
	 * Any single false serves the crawler HTML, so this is the assertion
	 * that actually describes the bug. */
	const gate = [
		['weakMap', !!G.WeakMap],
		['promise', !!G.Promise],
		['globalThis', typeof G.globalThis !== 'undefined'],
		['replaceAll', !!String.prototype.replaceAll],
		['supports', typeof G.CSS.supports === 'function'],
		['aspectRatio', sup('aspect-ratio: 1')],
		['relativeColor', sup('(color: hsl(from white h s l))')],
		['subgrid', sup('(grid-template-rows: subgrid)')]
	];

	for (const [name, passed] of gate) {
		ok('browser-detect: ' + name, passed === true, passed);
	}
}

function testInterfaceNames(G) {
	/* Telegram Web K shadows the constructor under its OWN .name. */
	for (const n of ['Worker', 'Response', 'Request', 'BroadcastChannel',
			 'TransformStream', 'DecompressionStream']) {
		ok(n + '.name is "' + n + '"', G[n] && G[n].name === n,
		   G[n] && G[n].name);
	}
	/* ...and an alias must not rename the interface it aliases. */
	ok('an alias does not rename its primary',
	   G.DOMPoint.name === 'DOMPoint' && G.DOMMatrix.name === 'DOMMatrix',
	   G.DOMPoint.name + '/' + G.DOMMatrix.name);
}

/* A stand-in for the XHR binding, serving a fixed set of URLs on a task.
 * Only what WorkerImpl._fetchSource uses: open/send/readyState/status/
 * responseText/onreadystatechange. */
function fakeXHR(files) {
	return function XMLHttpRequest() {
		this.readyState = 0;
		this.status = 0;
		this.responseText = '';
		this.onreadystatechange = null;
		this.open = function (method, url) { this._url = url; };
		this.send = function () {
			const self = this;
			setTimeout(() => {
				const body = files[self._url];

				self.readyState = 4;
				self.status = body === undefined ? 404 : 200;
				self.responseText = body === undefined ? '' : body;
				if (self.onreadystatechange) self.onreadystatechange();
			}, 0);
		};
	};
}

async function testHttpWorker() {
	const WORKER = 'https://example.test/mt.worker.js?v=1';
	const G = loadPolyfill([], {
		XMLHttpRequest: fakeXHR({
			[WORKER]: `
				self.onmessage = function (e) {
				  if (e.ports && e.ports.length) {
				    e.ports[0].postMessage('via-port:' + e.data);
				    return;
				  }
				  if (e.data === 'timers') {
				    self.setTimeout(function () {
				      postMessage('timer:' + (typeof self.setInterval) +
				                  ':' + (typeof self.fetch) +
				                  ':' + (typeof self.document));
				    }, 0);
				    return;
				  }
				  if (e.data === 'where') {
				    postMessage(location.pathname + '|' +
				                location.search.indexOf('v=1'));
				    return;
				  }
				  postMessage('echo:' + e.data);
				};`
		})
	});

	const w = new G.Worker(WORKER);
	const first = new Promise((res) => { w.onmessage = (e) => res(e.data); });

	/* Posted before the fetch can possibly have finished: the queue is what
	 * makes an async boot safe. */
	w.postMessage('hello');
	ok('a http(s) worker script is fetched and run',
	   (await Promise.race([first, sleep(2000).then(() => 'TIMEOUT')]))
		=== 'echo:hello', 'no reply');

	/* A transferred MessagePort has to arrive as event.ports[0]. */
	const chan = new G.MessageChannel();
	const viaPort = new Promise((res) => {
		chan.port1.onmessage = (e) => res(e.data);
		if (chan.port1.start) chan.port1.start();
	});

	w.postMessage('ping', [chan.port2]);
	ok('a transferred MessagePort reaches the worker',
	   (await Promise.race([viaPort, sleep(2000).then(() => 'TIMEOUT')]))
		=== 'via-port:ping', 'no reply');

	/* A worker reads its own query string; `{href: url}` alone made that
	 * "cannot read property 'indexOf' of undefined". */
	const where = new Promise((res) => { w.onmessage = (e) => res(e.data); });

	w.postMessage('where');
	ok('the worker location has pathname and search',
	   (await Promise.race([where, sleep(2000).then(() => 'TIMEOUT')]))
		=== '/mt.worker.js|1', 'wrong location');

	/* Worker globals reached through `self.` rather than bare. */
	const timers = new Promise((res) => { w.onmessage = (e) => res(e.data); });

	w.postMessage('timers');
	ok('self.setTimeout and friends exist in the worker scope',
	   (await Promise.race([timers, sleep(2000).then(() => 'TIMEOUT')]))
		=== 'timer:function:function:undefined', 'missing');

	/* A URL that is not there still reports error rather than hanging. */
	const dead = new G.Worker('https://example.test/missing.js');
	const err = new Promise((res) => { dead.onerror = (e) => res(e.message); });

	ok('an unreadable worker URL still reports error',
	   /could not be read/.test(
		await Promise.race([err, sleep(2000).then(() => 'TIMEOUT')])),
	   'no error event');
}

async function testPortTransfer(G) {
	/* A MessagePort sent THROUGH a port must arrive in event.ports --
	 * Telegram Web K hands its worker pool their channels that way. */
	const outer = new G.MessageChannel();
	const inner = new G.MessageChannel();
	const got = new Promise((res) => {
		outer.port2.onmessage = (e) => res(e);
	});

	outer.port1.postMessage('take this', [inner.port2]);

	const e = await Promise.race([got, sleep(2000).then(() => null)]);

	ok('a port sent through a port arrives in event.ports',
	   e !== null && e.ports && e.ports.length === 1,
	   e === null ? 'timeout' : ('ports=' + (e.ports && e.ports.length)));
	if (e === null || e.ports.length !== 1) { return; }

	/* ...and it is the live end of the inner channel. */
	const relayed = new Promise((r) => { inner.port1.onmessage = (x) => r(x.data); });

	e.ports[0].postMessage('hello through the relay');
	ok('the transferred port still works',
	   (await Promise.race([relayed, sleep(2000).then(() => 'TIMEOUT')]))
		=== 'hello through the relay', 'no reply');

	/* Queued before start(): the ports must survive the queue too. */
	const later = new G.MessageChannel();
	const extra = new G.MessageChannel();
	const seen = new Promise((r) => {
		setTimeout(() => { later.port2.onmessage = (x) => r(x); }, 30);
	});

	later.port1.postMessage('queued', [extra.port2]);
	const q = await Promise.race([seen, sleep(2000).then(() => null)]);

	ok('ports survive the pre-start queue',
	   q !== null && q.ports && q.ports.length === 1,
	   q === null ? 'timeout' : ('ports=' + (q.ports && q.ports.length)));
}

async function testBroadcastChannel(G) {
	ok('BroadcastChannel defined', typeof G.BroadcastChannel === 'function',
	   typeof G.BroadcastChannel);

	const a = new G.BroadcastChannel('room');
	const b = new G.BroadcastChannel('room');
	const c = new G.BroadcastChannel('other');
	const seen = [];

	ok('channel .name', a.name === 'room', a.name);

	a.onmessage = (e) => seen.push(['a', e.data]);
	b.addEventListener('message', (e) => seen.push(['b', e.data, e.origin]));
	c.onmessage = (e) => seen.push(['c', e.data]);

	a.postMessage('hi');
	ok('delivery is a task, not synchronous', seen.length === 0,
	   JSON.stringify(seen));

	await sleep(5);
	ok('the same-name peer hears it, the sender and the other name do not',
	   JSON.stringify(seen) ===
		JSON.stringify([['b', 'hi', 'https://example.test']]),
	   JSON.stringify(seen));

	seen.length = 0;
	b.close();
	a.postMessage('after close');
	await sleep(5);
	ok('a closed channel hears nothing', seen.length === 0,
	   JSON.stringify(seen));

	let threw = null;
	try { b.postMessage('x'); } catch (e) { threw = e; }
	ok('postMessage on a closed channel throws InvalidStateError',
	   threw !== null && threw.name === 'InvalidStateError', String(threw));

	{
		/* The registry is keyed by name: a name that collides with
		 * something on Object.prototype must still work. */
		const d = new G.BroadcastChannel('__proto__');
		const e = new G.BroadcastChannel('__proto__');
		let got = null;

		e.onmessage = (ev) => { got = ev.data; };
		d.postMessage(42);
		await sleep(5);
		ok('a channel named __proto__ works', got === 42, String(got));
	}
}

async function testWorker(G) {
	ok('Worker defined', typeof G.Worker === 'function', typeof G.Worker);

	/* The exact shape techpowerup.com's bot wall uses: a Blob-built worker
	 * whose script is a capability probe, read back through onmessage. */
	const probe = [
		'var r = {};',
		'r.subtleInWorker = (typeof crypto !== "undefined" && !!crypto.subtle',
		'  && typeof crypto.subtle.digest === "function");',
		'r.hasSelfChrome = typeof self.chrome !== "undefined";',
		'r.inWorker = (typeof document === "undefined" &&',
		'              typeof window === "undefined");',
		'r.isWorkerScope = (typeof WorkerGlobalScope !== "undefined" &&',
		'                   self instanceof WorkerGlobalScope);',
		'r.isDedicated = (typeof DedicatedWorkerGlobalScope !== "undefined"',
		'                 && self instanceof DedicatedWorkerGlobalScope);',
		'onmessage = function (e) {',
		'  r.challengeEcho = e.data;',
		'  self.postMessage(r);',
		'};'
	].join('\n');

	/* On the device this is the polyfill's own createObjectURL, which
	   hands back a data: URL carrying the blob's bytes; node's URL has no
	   such method, so build the same shape by hand there. */
	const blobURL = (src) =>
		(G.URL && typeof G.URL.createObjectURL === 'function')
			? G.URL.createObjectURL(
				new G.Blob([src], { type: 'application/javascript' }))
			: 'data:application/javascript,' + encodeURIComponent(src);

	const url = blobURL(probe);
	const w = new G.Worker(url);
	let got = null;
	let err = null;

	w.onmessage = (e) => { got = e.data; };
	w.onerror = (e) => { err = e.message; };

	/* Posted before the script can possibly have run: it must be queued,
	   not dropped -- the ordering every worker caller relies on. */
	w.postMessage('CH-42');

	await sleep(30);

	ok('worker ran instead of erroring', err === null, String(err));
	ok('worker replied', got !== null, JSON.stringify(got));
	ok('challenge echoed back', got && got.challengeEcho === 'CH-42',
	   JSON.stringify(got));
	ok('crypto.subtle.digest visible in the worker',
	   got && got.subtleInWorker === true, JSON.stringify(got));
	ok('document/window shadowed, so it reads as a worker',
	   got && got.inWorker === true, JSON.stringify(got));
	ok('self.chrome absent', got && got.hasSelfChrome === false,
	   JSON.stringify(got));
	/* The instanceof form of "am I in a worker" -- Telegram Web K's message
	 * port registers itself only when this answers true. */
	ok('self instanceof WorkerGlobalScope', got && got.isWorkerScope === true,
	   JSON.stringify(got));
	ok('self instanceof DedicatedWorkerGlobalScope',
	   got && got.isDedicated === true, JSON.stringify(got));
	/* The page must not even carry the NAME. WorkerGlobalScope is defined
	 * only in a worker's global scope, and Facebook's bootloader decides
	 * which side it is running on with `typeof WorkerGlobalScope ==
	 * "function"` -- with it on the window every page believed it was a
	 * worker and nothing lazily loaded ever arrived (meta.com,
	 * 2026-09-09). The constructors live on the scope object instead,
	 * which is where the identity test above reads them from. */
	ok('the PAGE has no WorkerGlobalScope at all',
	   typeof G.WorkerGlobalScope === 'undefined',
	   typeof G.WorkerGlobalScope);

	{
		/* A worker that posts on its own, with no message in: the reply
		   must still arrive after onmessage is assigned. */
		const u2 = blobURL('self.postMessage("early");');
		const w2 = new G.Worker(u2);
		let seen = null;

		w2.onmessage = (e) => { seen = e.data; };
		await sleep(30);
		ok('a worker that posts immediately is still heard',
		   seen === 'early', String(seen));
	}

	{
		/* addEventListener on the worker side, not just onmessage. */
		const u3 = blobURL(
			['self.addEventListener("message", function (e) {',
			 '  self.postMessage(e.data * 2);',
			 '});'].join('\n'));
		const w3 = new G.Worker(u3);
		let seen = null;

		w3.onmessage = (e) => { seen = e.data; };
		w3.postMessage(21);
		await sleep(30);
		ok('worker-side addEventListener receives', seen === 42,
		   String(seen));
	}

	{
		/* terminate() before the boot task runs: nothing may fire. */
		const u4 = blobURL('self.postMessage("nope");');
		const w4 = new G.Worker(u4);
		let seen = null;

		w4.onmessage = (e) => { seen = e.data; };
		w4.terminate();
		await sleep(30);
		ok('terminate() before boot silences the worker', seen === null,
		   String(seen));
	}

	{
		/* A script that cannot compile falls back to the error event. */
		const u5 = blobURL('this is not javascript (((');
		const w5 = new G.Worker(u5);
		let msg = null;

		w5.onerror = (e) => { msg = e.message; };
		await sleep(30);
		ok('a broken script reports error rather than silence',
		   typeof msg === 'string' && msg.length > 0, String(msg));
	}

	{
		/* A http worker URL cannot be read without a fetch: the honest
		   answer is still the error event. */
		const w6 = new G.Worker('https://example.test/w.js');
		let msg = null;

		w6.onerror = (e) => { msg = e.message; };
		await sleep(30);
		ok('a non-Blob worker URL reports error',
		   typeof msg === 'string' && msg.length > 0, String(msg));
	}
}

/* apple.com's scroll-animation system calls `new DOMMatrix(computed
   transform)` for every element it registers, and a throw there took out
   the whole registration loop -- including the lazy-image loader. */
function testDOMMatrix(G) {
	const M = G.DOMMatrix;
	const str = (m) => String(m);

	ok('DOMMatrix defined', typeof M === 'function', typeof M);
	if (typeof M !== 'function') return;

	ok('DOMMatrixReadOnly defined',
	   typeof G.DOMMatrixReadOnly === 'function',
	   typeof G.DOMMatrixReadOnly);
	ok('WebKitCSSMatrix aliases it', G.WebKitCSSMatrix === M,
	   String(G.WebKitCSSMatrix));

	ok('no argument is the identity', new M().isIdentity, str(new M()));
	ok('identity is 2D', new M().is2D === true, String(new M().is2D));

	/* The three strings a computed `transform` can actually be here. */
	ok('"none" parses', str(new M('none')) === 'matrix(1, 0, 0, 1, 0, 0)',
	   str(new M('none')));
	ok('"" parses', str(new M('')) === 'matrix(1, 0, 0, 1, 0, 0)',
	   str(new M('')));
	ok('matrix() round-trips',
	   str(new M('matrix(1, 0, 0, 1, 5, 6)')) === 'matrix(1, 0, 0, 1, 5, 6)',
	   str(new M('matrix(1, 0, 0, 1, 5, 6)')));

	ok('translate()', str(new M('translate(10px, 20px)')) ===
	   'matrix(1, 0, 0, 1, 10, 20)', str(new M('translate(10px, 20px)')));
	ok('translate() with one argument leaves y at 0',
	   str(new M('translate(10px)')) === 'matrix(1, 0, 0, 1, 10, 0)',
	   str(new M('translate(10px)')));

	const r = new M('rotate(90deg)');
	ok('rotate(90deg)', Math.abs(r.b - 1) < 1e-9 && Math.abs(r.c + 1) < 1e-9,
	   str(r));
	ok('rotate(0.25turn) matches rotate(90deg)',
	   Math.abs(new M('rotate(0.25turn)').b - 1) < 1e-9,
	   str(new M('rotate(0.25turn)')));

	/* Functions compose left to right, leftmost applied last. */
	const c = new M('translate(10px) scale(2)');
	ok('a transform list composes in order',
	   str(c) === 'matrix(2, 0, 0, 2, 10, 0)', str(c));

	const t3 = new M('translate3d(1px, 2px, 3px)');
	ok('a 3D function makes the matrix 3D', t3.is2D === false, str(t3));
	ok('translate3d fills m41..m43',
	   t3.m41 === 1 && t3.m42 === 2 && t3.m43 === 3, str(t3));
	ok('a 3D matrix serialises as matrix3d',
	   str(t3).indexOf('matrix3d(') === 0, str(t3));

	/* This port has no matrix serialisation of its own, so an inline
	   percentage translate reaches the constructor verbatim. It must not
	   throw -- that is the failure this section exists to prevent. */
	ok('a percentage translate survives as zero',
	   str(new M('translate(-50%, -50%)')) === 'matrix(1, 0, 0, 1, 0, 0)',
	   str(new M('translate(-50%, -50%)')));

	let threw = 'nothing';
	try { new M('garbage(1)'); } catch (e) { threw = e && e.name; }
	ok('an unknown function is a SyntaxError', threw === 'SyntaxError', threw);

	/* Apple reads the sixteen elements by name off the matrix. */
	const m3 = new M('matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0, 4,5,6,1)');
	let named = true;
	for (let col = 1; col <= 4; col++)
		for (let row = 1; row <= 4; row++)
			if (typeof m3['m' + col + row] !== 'number') named = false;
	ok('m11..m44 are all readable numbers', named, str(m3));

	const two = new M('matrix(1, 2, 3, 4, 5, 6)');
	ok('a..f alias m11/m12/m21/m22/m41/m42',
	   two.a === 1 && two.b === 2 && two.c === 3 &&
	   two.d === 4 && two.e === 5 && two.f === 6, str(two));
	two.e = 9;
	ok('writing e moves m41', two.m41 === 9, str(two));

	const base = new M('translate(3px, 4px)');
	ok('inverse() undoes a translate',
	   str(base.inverse()) === 'matrix(1, 0, 0, 1, -3, -4)',
	   str(base.inverse()));
	ok('inverse() leaves the receiver alone',
	   str(base) === 'matrix(1, 0, 0, 1, 3, 4)', str(base));
	ok('invertSelf() does not',
	   str(new M('translate(3px, 4px)').invertSelf()) ===
	   'matrix(1, 0, 0, 1, -3, -4)',
	   str(new M('translate(3px, 4px)').invertSelf()));

	const p = new M('translate(5px, 5px)').transformPoint({ x: 1, y: 2 });
	ok('transformPoint applies the translation', p.x === 6 && p.y === 7,
	   p.x + ',' + p.y);

	ok('multiply() post-multiplies',
	   str(new M('translate(10px)').multiply(new M('scale(2)'))) ===
	   'matrix(2, 0, 0, 2, 10, 0)',
	   str(new M('translate(10px)').multiply(new M('scale(2)'))));

	ok('a 6-element sequence is the 2D six',
	   str(new M([1, 2, 3, 4, 5, 6])) === 'matrix(1, 2, 3, 4, 5, 6)',
	   str(new M([1, 2, 3, 4, 5, 6])));
	ok('fromMatrix() reads a dictionary',
	   str(M.fromMatrix({ a: 2, d: 3 })) === 'matrix(2, 0, 0, 3, 0, 0)',
	   str(M.fromMatrix({ a: 2, d: 3 })));
	ok('setMatrixValue() reparses in place',
	   str(new M().setMatrixValue('scale(3)')) === 'matrix(3, 0, 0, 3, 0, 0)',
	   str(new M().setMatrixValue('scale(3)')));
	ok('a DOMMatrix is a DOMMatrixReadOnly',
	   new M() instanceof G.DOMMatrixReadOnly, 'no');
	ok('toFloat64Array has sixteen elements',
	   new M().toFloat64Array().length === 16,
	   String(new M().toFloat64Array().length));
}

/* A tree of plain objects with just the links the traversers walk. */
function fakeTree() {
	const doc = { nodeType: 9, addEventListener() { } };

	function node(nodeType, nodeName, children) {
		const n = {
			nodeType, nodeName, ownerDocument: doc,
			parentNode: null, firstChild: null, lastChild: null,
			nextSibling: null, previousSibling: null
		};
		let prev = null;

		for (const c of children || []) {
			c.parentNode = n;
			c.previousSibling = prev;
			if (prev) prev.nextSibling = c;
			else n.firstChild = c;
			prev = c;
		}
		n.lastChild = prev;
		return n;
	}

	const em = node(1, 'EM', []);
	const root = node(1, 'DIV', [
		node(1, 'SPAN', [node(3, '#text', [])]),
		node(1, 'P', [em]),
		node(3, '#text', [])
	]);

	root.ownerDocument = doc;
	return { doc, root };
}

function testTraversal(G) {
	ok('TreeWalker is a global', typeof G.TreeWalker === 'function',
	   typeof G.TreeWalker);
	ok('NodeIterator is a global', typeof G.NodeIterator === 'function',
	   typeof G.NodeIterator);
	ok('NodeFilter is a global', typeof G.NodeFilter === 'object',
	   typeof G.NodeFilter);
	ok('TreeWalker carries the NodeFilter constants',
	   G.TreeWalker.SHOW_ELEMENT === 1 &&
	   G.TreeWalker.FILTER_ACCEPT === 1 &&
	   G.TreeWalker.SHOW_ALL === 0xFFFFFFFF,
	   String(G.TreeWalker.SHOW_ELEMENT));

	let threw = null;

	try { new G.TreeWalker(); } catch (e) { threw = e; }
	ok('new TreeWalker() is an illegal constructor',
	   threw instanceof G.TypeError || (threw && threw.name === 'TypeError'),
	   String(threw));

	const { doc, root } = fakeTree();
	const create = (name, ...args) =>
		G.Document.prototype[name].apply(doc, args);

	const w = create('createTreeWalker', root, G.NodeFilter.SHOW_ELEMENT,
			 null);

	ok('createTreeWalker() returns a TreeWalker',
	   w instanceof G.TreeWalker, String(w));
	ok('the walker starts on its root', w.currentNode === root,
	   String(w.currentNode && w.currentNode.nodeName));

	const walked = [];
	for (let n = w.nextNode(); n; n = w.nextNode()) walked.push(n.nodeName);
	ok('nextNode() walks elements in document order, skipping text',
	   walked.join(',') === 'SPAN,P,EM', walked.join(','));

	const back = [];
	for (let n = w.previousNode(); n; n = w.previousNode())
		back.push(n.nodeName);
	ok('previousNode() walks back to the root',
	   back.join(',') === 'P,SPAN,DIV', back.join(','));

	const it = create('createNodeIterator', root, G.NodeFilter.SHOW_ELEMENT,
			  null);

	ok('createNodeIterator() returns a NodeIterator',
	   it instanceof G.NodeIterator, String(it));

	const seen = [];
	for (let n = it.nextNode(); n; n = it.nextNode()) seen.push(n.nodeName);
	ok('the iterator yields the root first',
	   seen.join(',') === 'DIV,SPAN,P,EM', seen.join(','));

	/* A filter that rejects a subtree prunes it for the walker and merely
	 * skips the one node for the iterator -- the difference between the
	 * two interfaces, and the reason a page picks one over the other. */
	const prune = create('createTreeWalker', root,
			     G.NodeFilter.SHOW_ELEMENT,
			     (n) => (n.nodeName === 'P'
				     ? G.NodeFilter.FILTER_REJECT
				     : G.NodeFilter.FILTER_ACCEPT));
	const pruned = [];

	for (let n = prune.nextNode(); n; n = prune.nextNode())
		pruned.push(n.nodeName);
	ok('FILTER_REJECT prunes the subtree in a TreeWalker',
	   pruned.join(',') === 'SPAN', pruned.join(','));
}

async function testWebLocks(G) {
	const locks = G.navigator.locks;

	ok('navigator.locks exists',
	   !!locks && typeof locks.request === 'function', typeof locks);
	ok('LockManager is a global', typeof G.LockManager === 'function',
	   typeof G.LockManager);
	ok('navigator.locks is a LockManager',
	   locks instanceof G.LockManager, String(locks));

	/* -- exclusive locks serialise ---------------------------------- */
	const order = [];
	let releaseFirst;
	const first = locks.request('res', (lock) => {
		order.push(lock.name + ':' + lock.mode);
		return new Promise((r) => { releaseFirst = r; });
	});
	const second = locks.request('res', () => { order.push('second'); });

	await sleep(0);
	ok('the callback gets a Lock naming what it holds',
	   order.join(',') === 'res:exclusive', order.join(','));

	const q = await locks.query();
	ok('query() reports one held and one pending',
	   q.held.length === 1 && q.held[0].name === 'res' &&
	   q.held[0].mode === 'exclusive' && q.pending.length === 1,
	   JSON.stringify(q));

	let handed = 'never called';
	await locks.request('res', { ifAvailable: true },
			    (lock) => { handed = lock; });
	ok('ifAvailable hands the callback null while the lock is held',
	   handed === null, String(handed));

	/* A different name is a different lock. */
	let other = false;
	await locks.request('elsewhere', () => { other = true; });
	ok('a request for another name is not blocked', other, 'blocked');

	releaseFirst('value');
	ok('request() resolves with what the callback returned',
	   (await first) === 'value', String(await first));
	await second;
	ok('the queued request ran only after the release',
	   order.join(',') === 'res:exclusive,second', order.join(','));

	/* -- shared locks share, and do not overtake ---------------------- */
	const running = [];
	let releaseA, releaseB;
	const shA = locks.request('sh', { mode: 'shared' }, () => {
		running.push('A');
		return new Promise((r) => { releaseA = r; });
	});
	const shB = locks.request('sh', { mode: 'shared' }, () => {
		running.push('B');
		return new Promise((r) => { releaseB = r; });
	});
	let exclusiveRan = false;
	const ex = locks.request('sh', () => { exclusiveRan = true; });
	let lateShared = false;
	const shC = locks.request('sh', { mode: 'shared' },
				  () => { lateShared = true; });

	await sleep(0);
	ok('two shared holders run at once', running.join(',') === 'A,B',
	   running.join(','));
	ok('an exclusive request waits behind them', !exclusiveRan, 'ran');
	ok('a shared request queued behind it does not overtake it',
	   !lateShared, 'ran');

	releaseA();
	releaseB();
	await shA;
	await shB;
	await ex;
	await shC;
	ok('the exclusive request runs once both shared holders release',
	   exclusiveRan && lateShared, exclusiveRan + ',' + lateShared);

	/* -- steal -------------------------------------------------------- */
	let releaseVictim;
	const victim = locks.request('st',
				     () => new Promise((r) => {
					     releaseVictim = r;
				     }));

	await sleep(0);
	let stolen = null;
	await locks.request('st', { steal: true },
			    (lock) => { stolen = lock.name; });
	ok('steal grants the lock immediately', stolen === 'st', String(stolen));

	let victimErr = null;
	try { await victim; } catch (e) { victimErr = e; }
	ok('the robbed holder is rejected with AbortError',
	   !!victimErr && victimErr.name === 'AbortError', String(victimErr));
	releaseVictim();

	/* -- AbortSignal -------------------------------------------------- */
	let releaseHolder;
	const holder = locks.request('ab',
				     () => new Promise((r) => {
					     releaseHolder = r;
				     }));

	await sleep(0);
	const ac = new G.AbortController();
	let abortedRan = false;
	const aborted = locks.request('ab', { signal: ac.signal },
				      () => { abortedRan = true; });

	ac.abort();

	let abortErr = null;
	try { await aborted; } catch (e) { abortErr = e; }
	ok('an aborted pending request rejects with AbortError',
	   !!abortErr && abortErr.name === 'AbortError', String(abortErr));
	ok('the aborted request never ran its callback', !abortedRan, 'ran');

	releaseHolder();
	await holder;

	/* -- argument policing -------------------------------------------- */
	const rejects = async (what, p) => {
		let err = null;
		try { await p; } catch (e) { err = e; }
		ok(what, !!err, 'resolved');
		return err;
	};

	ok('a reserved name is a NotSupportedError',
	   (await rejects('a name starting with "-" rejects',
			  locks.request('-nope', () => { }))).name ===
	   'NotSupportedError', 'wrong name');
	await rejects('an unknown mode rejects',
		      locks.request('m', { mode: 'sideways' }, () => { }));
	await rejects('steal with a shared mode rejects',
		      locks.request('m', { mode: 'shared', steal: true },
				    () => { }));
	await rejects('steal together with ifAvailable rejects',
		      locks.request('m', { steal: true, ifAvailable: true },
				    () => { }));
	await rejects('a missing callback rejects',
		      locks.request('m'));

	await sleep(0);
	const done = await locks.query();
	ok('nothing is left held or pending',
	   done.held.length === 0 && done.pending.length === 0,
	   JSON.stringify(done));
}

function testValidityState(G) {
	ok('ValidityState is a global', typeof G.ValidityState === 'function',
	   typeof G.ValidityState);

	let threw = null;

	try { new G.ValidityState(); } catch (e) { threw = e; }
	ok('new ValidityState() is an illegal constructor',
	   !!threw && threw.name === 'TypeError', String(threw));

	const desc = Object.getOwnPropertyDescriptor(G.ValidityState.prototype,
						     'valid');

	ok('ValidityState.prototype.valid is an accessor',
	   !!desc && typeof desc.get === 'function', String(desc));
	ok('the IDL attributes are enumerable on the prototype',
	   !!desc && desc.enumerable === true, String(desc && desc.enumerable));

	const el = new G.HTMLInputElement();
	const v = el.validity;

	ok('element.validity is a ValidityState', v instanceof G.ValidityState,
	   String(v));
	ok('reading it twice gives the same object', el.validity === v, 'differs');
	ok('it reports the element as it stands',
	   v.valid === false && v.valueMissing === true,
	   v.valid + ',' + v.valueMissing);

	/* airgap.js's exact move: capture the object once, capture the
	 * prototype getter once, change the element, ask again. A snapshot
	 * object answers the old question for ever. */
	el.value = 'https://example.test/';
	ok('the captured object follows the element (it is live)',
	   desc.get.call(v) === true, String(desc.get.call(v)));
	ok('the flags follow too', v.valueMissing === false,
	   String(v.valueMissing));

	let bad = null;

	try { desc.get.call({}); } catch (e) { bad = e; }
	ok('the getter refuses a foreign receiver',
	   !!bad && bad.name === 'TypeError', String(bad));
}

const SVG_NS = 'http://www.w3.org/2000/svg';
const XHTML_NS = 'http://www.w3.org/1999/xhtml';

/* An element with the guest's prototype chain: an SVG-namespace node
 * inherits from the prototype __nsSvgProto() handed over, an HTML one from
 * Element.prototype. Which of the two a method landed on is what decides
 * whether a page can see it, so building nodes any other way tests nothing.
 * With no __nsSvgProto (the fallback arm) everything inherits from
 * Element.prototype and the namespace check on the accessors is what
 * separates them. */
function mkNode(G, ns, localName) {
	const svgProto = (ns === SVG_NS && typeof G.__nsSvgProto === 'function')
		? G.__nsSvgProto() : null;
	const el = Object.create(svgProto || G.Element.prototype);

	G.Element.call(el);
	el.nodeType = 1;
	el.namespaceURI = ns;
	if (localName !== undefined)
		el.localName = localName;
	return el;
}

function testCreateSVGRect(G) {
	const svgel = mkNode(G, SVG_NS);
	const div = mkNode(G, XHTML_NS);

	ok('an SVG element has createSVGRect (Leaflet Browser.svg)',
	   typeof svgel.createSVGRect === 'function',
	   typeof svgel.createSVGRect);
	ok('an HTML element does not',
	   div.createSVGRect === undefined, typeof div.createSVGRect);

	const r = svgel.createSVGRect();

	ok('it returns the spec\'s all-zero rect',
	   !!r && r.x === 0 && r.y === 0 && r.width === 0 && r.height === 0,
	   JSON.stringify(r));
}

/* viewBox is the one piece of SVG geometry scripts write. browserscore.dev
 * widens the box of its score dial before serialising it into a favicon:
 *
 *     let viewBox = clone.viewBox.baseVal;
 *     viewBox.x = viewBox.y = -6;
 *
 * With no SVGSVGElement binding that was "cannot read property 'baseVal' of
 * undefined". The attribute is the state, so a write has to show through
 * getAttribute() -- outerHTML is what the page serialises next. */
function testViewBox(G) {
	const svg = mkNode(G, SVG_NS, 'svg');
	const attrs = Object.create(null);

	svg.getAttribute = (n) => (n in attrs ? attrs[n] : null);
	svg.setAttribute = (n, v) => { attrs[n] = String(v); };

	const div = mkNode(G, XHTML_NS, 'div');

	ok('an HTML element has no viewBox', div.viewBox === undefined,
	   typeof div.viewBox);
	ok('a missing viewBox reads as zeroes',
	   svg.viewBox.baseVal.x === 0 && svg.viewBox.baseVal.width === 0,
	   JSON.stringify(svg.viewBox.baseVal));

	attrs.viewBox = '0 0 100 100';
	ok('the attribute is the state',
	   svg.viewBox.baseVal.width === 100 && svg.viewBox.baseVal.height === 100,
	   JSON.stringify(svg.viewBox.baseVal));

	const box = svg.viewBox.baseVal;

	box.x = box.y = -6;
	box.width = box.height = 105;
	ok('a write reaches the attribute',
	   attrs.viewBox === '-6 -6 105 105', attrs.viewBox);
	ok('...and reads back',
	   box.x === -6 && box.height === 105, JSON.stringify(box));

	attrs.viewBox = '0,0,10,20';
	ok('commas separate too',
	   svg.viewBox.baseVal.width === 10 && svg.viewBox.baseVal.height === 20,
	   JSON.stringify(svg.viewBox.baseVal));

	attrs.viewBox = 'nonsense';
	ok('a malformed viewBox reads as zeroes',
	   svg.viewBox.baseVal.width === 0, JSON.stringify(svg.viewBox.baseVal));
}

function testRequestIDL(G) {
	const proto = G.Request.prototype;
	const d = Object.getOwnPropertyDescriptor(proto, 'url');

	ok('Request.prototype.url is an accessor',
	   !!d && typeof d.get === 'function', String(d));
	ok('and it is enumerable, like an IDL attribute',
	   !!d && d.enumerable === true, String(d && d.enumerable));

	const req = new G.Request('/x');

	ok('the instance carries no enumerable own properties',
	   Object.keys(req).length === 0, JSON.stringify(Object.keys(req)));
	ok('the interface getter reads the instance', d.get.call(req) === '/x',
	   String(d.get.call(req)));
	ok('plain property access still works', req.url === '/x', req.url);
	ok('method defaults to GET', req.method === 'GET', req.method);
	ok('the declared-but-unacted attributes are there too',
	   req.cache === 'default' && req.redirect === 'follow' &&
	   'keepalive' in proto,
	   req.cache + ',' + req.redirect);

	const posted = new G.Request('/y', { method: 'POST', body: 'hi',
					     credentials: 'include' });

	ok('init reaches the accessors',
	   posted.method === 'POST' && posted.body === 'hi' &&
	   posted.credentials === 'include',
	   posted.method + ',' + posted.body + ',' + posted.credentials);

	const cloned = posted.clone();

	ok('clone() carries the state across',
	   cloned.url === '/y' && cloned.method === 'POST' &&
	   cloned.body === 'hi',
	   cloned.url + ',' + cloned.method + ',' + cloned.body);

	/* seznam.cz's regression: a URL first argument is stringified, not
	 * treated as a Request whose .url is undefined. */
	ok('a URL first argument is stringified',
	   new G.Request(new G.URL('https://a.test/b')).url ===
		'https://a.test/b',
	   new G.Request(new G.URL('https://a.test/b')).url);

	let bad = null;

	try { d.get.call({}); } catch (e) { bad = e; }
	ok('the getter refuses a foreign receiver',
	   !!bad && bad.name === 'TypeError', String(bad));
}

function testPerformanceIface(G) {
	ok('Performance is a global', typeof G.Performance === 'function',
	   typeof G.Performance);

	let threw = null;

	try { new G.Performance(); } catch (e) { threw = e; }
	ok('new Performance() is an illegal constructor',
	   !!threw && threw.name === 'TypeError', String(threw));

	ok('the engine object is an instance of it',
	   G.performance instanceof G.Performance, 'no');

	const d = Object.getOwnPropertyDescriptor(G.Performance.prototype,
						  'getEntries');

	ok('Performance.prototype.getEntries exists',
	   !!d && typeof d.value === 'function', String(d));
	ok('and it works called against the instance',
	   Array.isArray(d.value.call(G.performance)),
	   String(d.value.call(G.performance)));

	ok('the rest of the timeline is on the prototype too',
	   typeof G.Performance.prototype.getEntriesByType === 'function' &&
	   typeof G.Performance.prototype.mark === 'function' &&
	   typeof G.Performance.prototype.measure === 'function',
	   typeof G.Performance.prototype.mark);

	/* The splice must not have cost the engine's own members. */
	ok("the engine's now() survived", G.performance.now() === 123,
	   String(G.performance.now()));
	ok('and the interface has one as well',
	   typeof G.Performance.prototype.now === 'function' &&
	   G.Performance.prototype.now.call(G.performance) === 123,
	   String(G.Performance.prototype.now));

	G.performance.mark('probe');
	const marks = G.Performance.prototype.getEntriesByType
		.call(G.performance, 'mark');

	ok('a mark made through the instance is seen through the interface',
	   marks.length === 1 && marks[0].name === 'probe',
	   JSON.stringify(marks));
}

/* ---- OffscreenCanvas ---------------------------------------------------
 *
 * The implementation is delegation to a detached <canvas>, so what is worth
 * asserting is the joins: that the wrapper reaches the element at all, that
 * ctx.canvas points back at the OffscreenCanvas rather than at the element
 * behind it, that convertToBlob() turns this port's toBlob() reply into a
 * real Blob, and that transferToImageBitmap() leaves the source blank the
 * way "transfer" says it must.
 *
 * The sandbox has no DOM, so the canvas element is faked here: width and
 * height that clear the drawing on write (what the bindings do), a 2d
 * context that records its ops, and a toBlob() that calls back with the
 * {buffer,size,type} object HTMLCanvasElement.bnd actually hands over.
 * `Blob` is hidden so the polyfill's own BlobImpl is the one under test --
 * node's Blob would answer for it otherwise.
 */
function fakeCanvasEnv() {
	function HTMLCanvasElement() {
		this._w = 300;
		this._h = 150;
		this._ctx = null;
		this.ops = [];
	}

	for (const [prop, slot] of [['width', '_w'], ['height', '_h']]) {
		Object.defineProperty(HTMLCanvasElement.prototype, prop, {
			configurable: true,
			get() { return this[slot]; },
			/* A size write resets the bitmap -- always, even to the
			 * value already there. That is the spec, it is what
			 * nsk_canvas_reset_bitmap() does, and
			 * transferToImageBitmap() leans on it. */
			set(v) { this[slot] = v >>> 0; this.ops.length = 0; }
		});
	}

	HTMLCanvasElement.prototype.getContext = function (type) {
		if (String(type) !== '2d') return null;
		if (this._ctx === null) {
			const el = this;

			this._ctx = {
				_el: el,
				fillStyle: '#000',
				fillRect(x, y, w, h) {
					el.ops.push('fill ' + [x, y, w, h].join(',') +
						    ' ' + this.fillStyle);
				},
				drawImage(src) {
					el.ops.push('draw[' + src.ops.join('|') + ']');
				}
			};
			/* The real one is a prototype accessor answering the
			 * element; an own property on the instance is what the
			 * polyfill shadows it with. */
			Object.defineProperty(this._ctx, 'canvas',
					      { value: el, configurable: true });
		}
		return this._ctx;
	};

	HTMLCanvasElement.prototype.toBlob = function (cb, type, quality) {
		const bytes = new Uint8Array([0x89, 0x50, 0x4e, 0x47]);

		cb({
			buffer: bytes,
			size: bytes.length,
			type: String(type) === 'image/jpeg' ? 'image/jpeg' :
				'image/png',
			quality
		});
	};

	const document = {
		createElement(name) {
			if (String(name).toLowerCase() !== 'canvas') return {};
			return new HTMLCanvasElement();
		}
	};

	return { document, HTMLCanvasElement };
}

/* What has been drawn into whatever element backs this OffscreenCanvas.
 * ctx.canvas has been shadowed to answer the OffscreenCanvas, so the fake
 * context carries its element separately. */
function drawnOn(oc) {
	return oc.getContext('2d')._el.ops;
}

async function testOffscreenCanvas() {
	const env = fakeCanvasEnv();
	const G = loadPolyfill(['Blob'], env);
	const OC = G.OffscreenCanvas;
	let threw = null;

	ok('OffscreenCanvas is defined', typeof OC === 'function', typeof OC);
	if (typeof OC !== 'function') return;

	ok('and is published under its interface name',
	   OC.name === 'OffscreenCanvas', OC.name);
	ok('OffscreenCanvasRenderingContext2D is defined too',
	   typeof G.OffscreenCanvasRenderingContext2D === 'function',
	   typeof G.OffscreenCanvasRenderingContext2D);

	/* Both arguments are required, and it is a constructor. */
	try { new OC(); } catch (e) { threw = e; }
	ok('new OffscreenCanvas() with no size throws TypeError',
	   threw instanceof TypeError, String(threw));

	threw = null;
	try { OC(1, 1); } catch (e) { threw = e; }
	ok('calling it without new throws TypeError',
	   threw instanceof TypeError, String(threw));

	const oc = new OC(64, 32);

	ok('the size given is the size read back',
	   oc.width === 64 && oc.height === 32, oc.width + 'x' + oc.height);
	ok('Object.prototype.toString names it',
	   Object.prototype.toString.call(oc) === '[object OffscreenCanvas]',
	   Object.prototype.toString.call(oc));

	ok('getContext of a kind this port has not got is null',
	   oc.getContext('webgl') === null &&
	   oc.getContext('bitmaprenderer') === null,
	   String(oc.getContext('webgl')));

	const ctx = oc.getContext('2d');

	ok('getContext("2d") answers a context', ctx != null, String(ctx));
	ok('and the same one every time', oc.getContext('2d') === ctx,
	   String(oc.getContext('2d') === ctx));
	/* The join that matters: scripts read ctx.canvas.width far more often
	 * than they keep the OffscreenCanvas itself around. */
	ok('ctx.canvas is the OffscreenCanvas, not the element behind it',
	   ctx.canvas === oc, String(ctx.canvas === oc));
	ok('so ctx.canvas.width is the offscreen size',
	   ctx.canvas.width === 64, String(ctx.canvas.width));

	ctx.fillStyle = '#f00';
	ctx.fillRect(0, 0, 32, 32);
	ok('drawing reaches the backing canvas', drawnOn(oc).length === 1,
	   JSON.stringify(drawnOn(oc)));

	/* `oc.width = oc.width` is the canonical erase, and a render loop
	 * opens every frame with it. */
	oc.width = oc.width;
	ok('writing width clears the bitmap', drawnOn(oc).length === 0,
	   JSON.stringify(drawnOn(oc)));
	ok('and the size survives the clear', oc.width === 64,
	   String(oc.width));

	oc.height = 48;
	ok('height is writable through the wrapper', oc.height === 48,
	   String(oc.height));

	/* convertToBlob: the reply must be a Blob, not the {buffer,size,type}
	 * object the binding calls back with. */
	const png = await oc.convertToBlob();

	ok('convertToBlob resolves a Blob',
	   typeof G.Blob === 'function' && png instanceof G.Blob,
	   Object.prototype.toString.call(png));
	ok('with the encoded bytes in it', png && png.size === 4,
	   String(png && png.size));
	ok('and image/png by default', png && png.type === 'image/png',
	   String(png && png.type));

	const jpeg = await oc.convertToBlob({ type: 'image/jpeg',
					      quality: 0.5 });

	ok('the requested type is passed through',
	   jpeg && jpeg.type === 'image/jpeg', String(jpeg && jpeg.type));

	/* transferToImageBitmap: hands the pixels out, leaves blank behind. */
	ctx.fillRect(1, 2, 3, 4);
	ok('something is drawn before the transfer', drawnOn(oc).length === 1,
	   JSON.stringify(drawnOn(oc)));

	const bmp = oc.transferToImageBitmap();

	ok('transferToImageBitmap answers a drawable of the same size',
	   bmp != null && bmp.width === 64 && bmp.height === 48,
	   bmp && bmp.width + 'x' + bmp.height);
	ok('carrying what was drawn',
	   bmp != null && bmp.ops.length === 1 &&
	   bmp.ops[0].indexOf('draw[fill 1,2,3,4') === 0,
	   JSON.stringify(bmp && bmp.ops));
	ok('and it has the close() callers do call',
	   bmp != null && typeof bmp.close === 'function',
	   typeof (bmp && bmp.close));
	ok('the source is blank afterwards -- it was transferred',
	   drawnOn(oc).length === 0, JSON.stringify(drawnOn(oc)));

	/* contextlost/contextrestored never fire here, but registering for
	 * them must not be a TypeError. */
	let heard = null;

	oc.addEventListener('contextlost', function (e) { heard = e.type; });
	oc.dispatchEvent({ type: 'contextlost' });
	ok('it is an EventTarget', heard === 'contextlost', String(heard));

	/* transferControlToOffscreen: the other way to get one, and the only
	 * way a worker gets one. Same element behind it, so the draws land on
	 * the page's canvas. */
	const el = env.document.createElement('canvas');

	ok('canvas.transferControlToOffscreen exists',
	   typeof el.transferControlToOffscreen === 'function',
	   typeof el.transferControlToOffscreen);

	const handed = el.transferControlToOffscreen();

	ok('it hands over an OffscreenCanvas', handed instanceof OC,
	   String(handed instanceof OC));
	handed.getContext('2d').fillRect(0, 0, 8, 8);
	ok('whose drawing lands on the very same element',
	   el.ops.length === 1 && el.ops[0].indexOf('fill 0,0,8,8') === 0,
	   JSON.stringify(el.ops));

	threw = null;
	try { el.transferControlToOffscreen(); } catch (e) { threw = e; }
	ok('a second transfer throws', threw !== null, String(threw));

	/* And a worker can build one. This is the reason the name is on
	 * WORKER_SCOPE_GLOBALS: a worker body runs inside `with (self)`, so a
	 * bare `OffscreenCanvas` there is a property read on the scope object
	 * and finds nothing unless it was forwarded. The constructor itself is
	 * the page realm's, which is how it still has a document to build the
	 * backing canvas out of even though the worker cannot see one. */
	const probe = [
		'var r = {};',
		'r.hasName = typeof OffscreenCanvas;',
		'r.noDocument = typeof document;',
		'try {',
		'  var o = new OffscreenCanvas(3, 4);',
		'  r.size = o.width + "x" + o.height;',
		'  r.ctx = typeof o.getContext("2d");',
		'} catch (e) { r.err = String(e); }',
		'onmessage = function () { postMessage(r); };'
	].join('\n');
	/* A data: URL, not an object URL: this sandbox hides Blob so the
	 * polyfill's own string-backed one is under test elsewhere, and
	 * createObjectURL() of that one needs a btoa the sandbox has not got.
	 * The worker loader treats both the same. */
	const src = 'data:application/javascript,' + encodeURIComponent(probe);
	const w = new G.Worker(src);
	let got = null;

	w.onmessage = (e) => { got = e.data; };
	w.postMessage('go');
	await sleep(30);

	ok('a worker sees OffscreenCanvas by bare name',
	   got && got.hasName === 'function', JSON.stringify(got));
	ok('and it is a worker -- no document there',
	   got && got.noDocument === 'undefined', JSON.stringify(got));
	ok('a worker can construct one at the size it asked for',
	   got && got.size === '3x4', JSON.stringify(got));
	ok('and take a 2d context off it',
	   got && got.ctx === 'object', JSON.stringify(got));
}

/* Intl.NumberFormat, against the two probes @formatjs/intl-numberformat
 * runs before it decides to install itself, and against node's own ICU for
 * the shapes a page actually renders. Failing the ES2023 probe cost olx.ua
 * 37.9s in the locale matcher plus the whole polyfill download, so these
 * two asserts are the point of this block. Intl has to be ABSENT or the
 * file's own guard hands the sandbox node's implementation. */
function testNumberFormat() {
	const NF = loadPolyfill(['Intl']).Intl.NumberFormat;
	const same = (name, opts, n, locale) => {
		const got = new NF(locale || 'en', opts).format(n);
		const want = new Intl.NumberFormat(locale || 'en', opts).format(n);

		ok(name, got === want, got + ' want ' + want);
	};

	ok('NumberFormat @formatjs supportsES2020',
	   new NF('en', {style: 'unit', unit: 'bit', unitDisplay: 'long',
			 notation: 'scientific'}).format(10000) === '1E4 bits',
	   new NF('en', {style: 'unit', unit: 'bit', unitDisplay: 'long',
			 notation: 'scientific'}).format(10000));
	ok('NumberFormat @formatjs supportsES2023',
	   new NF('en', {notation: 'compact', minimumSignificantDigits: 3,
			 maximumSignificantDigits: 3,
			 minimumFractionDigits: 2, maximumFractionDigits: 2,
			 roundingPriority: 'morePrecision'}).format(1e8) ===
	     '100.00M',
	   new NF('en', {notation: 'compact', minimumSignificantDigits: 3,
			 maximumSignificantDigits: 3,
			 minimumFractionDigits: 2, maximumFractionDigits: 2,
			 roundingPriority: 'morePrecision'}).format(1e8));

	for (const n of [1234, 9999, 12345, 999999, 1234567, 1.5e9]) {
		same('NumberFormat compact ' + n, {notation: 'compact'}, n);
	}
	same('NumberFormat sigdigits', {maximumSignificantDigits: 3}, 1234.5678);
	same('NumberFormat uk grouping', {}, 1234567.891, 'uk');
	same('NumberFormat pl min2 grouping', {}, 1234.5, 'pl');
	same('NumberFormat uk currency',
	     {style: 'currency', currency: 'UAH'}, 12500, 'uk');
	same('NumberFormat en currency negative',
	     {style: 'currency', currency: 'USD'}, -5);
	same('NumberFormat percent', {style: 'percent'}, 0.256);

	/* The guest's pow() is not exact: on ColibriOS pow(10,3) lands just
	 * above 1000, so 1e4/pow(10,3) is 9.999999999999999, and the ES2020
	 * probe came out "10E3 bits" instead of "1E4 bits" -- olx.ua downloaded
	 * the polyfill for a year over that one ulp. The host's pow() is right,
	 * so nothing here could see it until the formatter stopped using pow at
	 * all. Perturb it the way the guest does and the outputs must not move. */
	const skewed = Object.create(Math);

	Object.defineProperty(skewed, 'pow', {
		value: (x, y) => {
			const v = Math.pow(x, y);

			return (x === 10 && y === Math.floor(y) && y >= 0 && y < 23) ?
				 v * (1 + Number.EPSILON) : v;
		}
	});

	const skewedNF = loadPolyfill(['Intl'], {Math: skewed}).Intl.NumberFormat;

	ok('NumberFormat ES2020 survives an inexact pow()',
	   new skewedNF('en', {style: 'unit', unit: 'bit', unitDisplay: 'long',
			       notation: 'scientific'}).format(10000) ===
	     '1E4 bits',
	   new skewedNF('en', {style: 'unit', unit: 'bit', unitDisplay: 'long',
			       notation: 'scientific'}).format(10000));
	for (const n of [1e4, 1e6, 1234, 0.001, 999999]) {
		ok('NumberFormat scientific survives inexact pow() ' + n,
		   new skewedNF('en', {notation: 'scientific'}).format(n) ===
		     new NF('en', {notation: 'scientific'}).format(n),
		   new skewedNF('en', {notation: 'scientific'}).format(n));
		ok('NumberFormat compact survives inexact pow() ' + n,
		   new skewedNF('en', {notation: 'compact'}).format(n) ===
		     new NF('en', {notation: 'compact'}).format(n),
		   new skewedNF('en', {notation: 'compact'}).format(n));
	}
}

/* Number.prototype.toLocaleString. The engine's own is toString under
 * another name -- it accepts the arguments and ignores them -- so every
 * ECMA-402 shape came back as a raw double. browserscore.dev renders its
 * headline score with {style: 'percent', maximumFractionDigits: 0} and got
 * "0.44976547105098635" where a browser shows "45%": nineteen digits at h1
 * size laid the document out 2251px wide in a 1015px window. */
function testNumberToLocaleString() {
	const G = loadPolyfill(['Intl']);
	const tls = G.Number.prototype.toLocaleString;
	const same = (name, n, locale, opts) => {
		const got = tls.call(n, locale, opts);
		const want = nativeToLocaleString.call(n, locale, opts);

		ok(name, got === want, got + ' want ' + want);
	};

	ok('toLocaleString is not the engine\'s toString',
	   tls !== Number.prototype.toString, String(tls === Number.prototype.toString));

	ok('browserscore.dev\'s percent(score)',
	   tls.call(0.44976547105098635, 'en-US',
		    {style: 'percent', minimumFractionDigits: 0,
		     maximumFractionDigits: 0}) === '45%',
	   tls.call(0.44976547105098635, 'en-US',
		    {style: 'percent', minimumFractionDigits: 0,
		     maximumFractionDigits: 0}));

	same('toLocaleString percent with decimals', 0.4497654710, 'en-US',
	     {style: 'percent', minimumFractionDigits: 0,
	      maximumFractionDigits: 2});
	/* Explicit 'en': with no locale at all the polyfill answers en while
	 * node answers the host's, and the assert would be about this
	 * machine's regional settings rather than about the method. */
	same('toLocaleString groups and rounds by default', 1234.5678, 'en',
	     undefined);
	same('toLocaleString honours minimumFractionDigits', 5, 'en',
	     {minimumFractionDigits: 2});
	same('toLocaleString formats a currency', 12.5, 'en',
	     {style: 'currency', currency: 'USD'});
	same('toLocaleString formats an integer', 1234567, 'en', undefined);

	/* No locale at all: the polyfill answers 'en' where node answers the
	 * host's, so this can only assert the shape, not the separators. */
	ok('no arguments at all still formats',
	   tls.call(1234567.891) === '1,234,567.891', tls.call(1234567.891));

	ok('a non-finite number still stringifies',
	   tls.call(NaN, 'en') === nativeToLocaleString.call(NaN, 'en'),
	   tls.call(NaN, 'en'));

	/* An option this formatter cannot honour must not turn a rendered
	 * number into an exception that takes the caller's frame down. */
	let threw = false;

	try {
		tls.call(1, 'en', {style: 'currency'});
	} catch (e) {
		threw = true;
	}
	ok('an option it cannot honour falls back instead of throwing',
	   threw === false, String(threw));
}

/* Intl.DateTimeFormat: the shapes pages read back. Highcharts 12 splits
 * its own 'es' output on ", ", " ", "/" and ":" to get calendar parts and
 * rebuilds the timestamp from them; the en-US answer the old formatter gave
 * for every locale made 2 September into 9 February, and a datetime axis
 * with one point walked from there in 1 ms steps for 129 s until the
 * watchdog killed it (speedtest.net/results, 2026-09-02). tools/hcticks.mjs
 * is the same arithmetic on its own; this pins the strings, against node's
 * ICU where the two agree by design. */
function testDateTimeFormat() {
	const DTF = loadPolyfill(['Intl']).Intl.DateTimeFormat;
	const ts = Date.UTC(2026, 8, 2, 15, 7, 32, 250);	/* Wed 2 Sep 2026 */
	const same = (name, locale, opts, when) => {
		const o = Object.assign({ timeZone: 'UTC' }, opts);
		const got = new DTF(locale, o).format(when ?? ts);
		const want = new Intl.DateTimeFormat(locale, o).format(when ?? ts);

		ok(name, got === want, got + ' want ' + want);
	};
	const HC = { weekday: 'narrow', day: 'numeric', month: 'numeric',
		     year: 'numeric', hour: 'numeric', minute: 'numeric',
		     second: 'numeric' };

	same('DateTimeFormat es Highcharts toParts shape', 'es', HC);
	same('DateTimeFormat es toParts shape at 00:30', 'es', HC,
	     Date.UTC(2026, 1, 9, 0, 30, 0));
	same('DateTimeFormat en-US numeric date', 'en-US',
	     { year: 'numeric', month: 'numeric', day: 'numeric' });
	same('DateTimeFormat en-US 12-hour time', 'en',
	     { hour: 'numeric', minute: 'numeric' });
	same('DateTimeFormat en-GB padded d/m/y', 'en-GB',
	     { year: 'numeric', month: 'numeric', day: 'numeric' });
	same('DateTimeFormat ru dotted date', 'ru',
	     { year: 'numeric', month: 'numeric', day: 'numeric' });
	same('DateTimeFormat ru 24-hour time', 'ru',
	     { hour: 'numeric', minute: 'numeric', second: 'numeric' });
	same('DateTimeFormat de dotted unpadded', 'de',
	     { year: 'numeric', month: 'numeric', day: 'numeric' });
	same('DateTimeFormat ja y/m/d', 'ja',
	     { year: 'numeric', month: 'numeric', day: 'numeric' });
	same('DateTimeFormat es narrow weekday', 'es', { weekday: 'narrow' });
	same('DateTimeFormat es long month standalone', 'es', { month: 'long' });
	same('DateTimeFormat ru long month standalone', 'ru', { month: 'long' });
	same('DateTimeFormat en long date', 'en',
	     { weekday: 'long', year: 'numeric', month: 'long', day: 'numeric' });
	same('DateTimeFormat es long date', 'es',
	     { weekday: 'long', year: 'numeric', month: 'long', day: 'numeric' });
	same('DateTimeFormat ru long date', 'ru',
	     { weekday: 'long', year: 'numeric', month: 'long', day: 'numeric' });
	same('DateTimeFormat hour12:false on en', 'en',
	     { hour: 'numeric', minute: 'numeric', hour12: false });
	same('DateTimeFormat fractionalSecondDigits', 'en',
	     { minute: 'numeric', second: 'numeric', fractionalSecondDigits: 3 });
	/* Fixed-offset zones shift the fields; Etc/GMT+3 is three hours WEST. */
	same('DateTimeFormat Etc/GMT-3 shifts the clock', 'es',
	     Object.assign({}, HC, { timeZone: 'Etc/GMT-3' }));
	same('DateTimeFormat Etc/GMT+3 shifts the other way', 'es',
	     Object.assign({}, HC, { timeZone: 'Etc/GMT+3' }));
	same('DateTimeFormat +05:30 offset', 'en',
	     { hour: 'numeric', minute: 'numeric', timeZone: '+05:30' });
	/* The zone name Highcharts parses its offset out of: split on
	 * /(GMT|:)/, Number()ed, so "GMT" or "GMT+0" both mean zero. */
	const z0 = new DTF('en', { timeZoneName: 'shortOffset', timeZone: 'UTC' }).format(0);
	ok('DateTimeFormat shortOffset UTC', /^1\/1\/1970, GMT(\+0)?$/.test(z0), z0);
	same('DateTimeFormat shortOffset Etc/GMT-3', 'en',
	     { timeZoneName: 'shortOffset', timeZone: 'Etc/GMT-3' }, 0);
	same('DateTimeFormat shortOffset with time', 'en',
	     { hour: 'numeric', timeZoneName: 'shortOffset', timeZone: 'Etc/GMT-3' }, 0);
	ok('DateTimeFormat resolvedOptions().locale is the tag asked for',
	   new DTF('es').resolvedOptions().locale === 'es',
	   new DTF('es').resolvedOptions().locale);
	ok('DateTimeFormat resolvedOptions().timeZone echoes the option',
	   new DTF('en', { timeZone: 'Europe/Kyiv' }).resolvedOptions().timeZone ===
	     'Europe/Kyiv');
	ok('DateTimeFormat still throws on dateStyle + components',
	   (() => { try { new DTF('en', { dateStyle: 'long', hour: 'numeric' });
			 return false; } catch (e) { return e instanceof TypeError; } })());
}

/* SVG getBBox() and the text-measuring methods, on a fake SVG tree. Text
 * width comes from a stand-in __nsTextWidth (half the font size per char),
 * so the numbers below are exact. Highcharts sizes every axis from
 * label.getBBox(); without it the plot area on speedtest.net/results was all
 * NaN (2026-09-02). */
function testSvgGeometry() {
	const G = loadPolyfill(undefined, undefined, { svgProto: true });
	const SVG = 'http://www.w3.org/2000/svg';
	/* Where the methods went: SVGElement.prototype, which is the object
	 * __nsSvgProto() handed over. SVG nodes below inherit from it, HTML
	 * ones from Element.prototype -- so `div.getBBox` is undefined by the
	 * chain rather than by a namespace check. */
	const SVGPROTO = G.__nsSvgProto();

	G.__nsTextWidth = (text, px) => text.length * px * 0.5;
	G.getComputedStyle = () => ({ fontSize: '16px', fontFamily: 'sans-serif',
				      fontWeight: '400', fontStyle: 'normal' });
	G.document = { documentElement: {} };

	const mk = (name, attrs, kids, ns) => {
		const el = Object.create((ns || SVG) === SVG ?
					 SVGPROTO : G.Element.prototype);

		el.nodeType = 1; el.localName = name; el.namespaceURI = ns || SVG;
		el.attrs = {}; el.style = {}; el.childNodes = []; el.parentNode = null;
		for (const k in (attrs || {})) el.attrs[k] = String(attrs[k]);
		Object.defineProperty(el, 'textContent', {
			get() {
				return el.childNodes.map(c => c.nodeType === 3 ?
					c.nodeValue : c.textContent).join('');
			}
		});
		for (const k of (kids || [])) {
			if (typeof k === 'string') {
				el.childNodes.push({ nodeType: 3, nodeValue: k });
			} else {
				k.parentNode = el;
				el.childNodes.push(k);
			}
		}
		return el;
	};
	const near = (b, x, y, w, h) => b && Math.abs(b.x - x) < 0.01 &&
		Math.abs(b.y - y) < 0.01 && Math.abs(b.width - w) < 0.01 &&
		Math.abs(b.height - h) < 0.01;
	const fmt = (b) => b ? [b.x, b.y, b.width, b.height].join(',') : String(b);

	const rect = mk('rect', { x: 10, y: 20, width: 30, height: 40 });
	const circle = mk('circle', { cx: 100, cy: 100, r: 25 });
	const path = mk('path', { d: 'M 200 20 L 260 20 L 260 60 Z' });
	const arcs = mk('path', { d: 'M 300 100 A 20 20 0 1 1 340 100 A 20 20 0 1 1 300 100 Z' });
	const g = mk('g', { transform: 'translate(100,50)' }, [
		mk('rect', { x: 0, y: 0, width: 10, height: 10 }),
		mk('rect', { x: 50, y: 60, width: 10, height: 10 })
	]);
	const text = mk('text', { x: 200, y: 150, 'text-anchor': 'middle' }, ['Mbps']);
	text.style.fontSize = '0.875rem';
	const text2 = mk('text', { x: 20, y: 180 }, ['Sep 2026']);
	const lines = mk('text', { x: 20, y: 190 }, [
		mk('tspan', { x: 20, dy: 0 }, ['line one']),
		mk('tspan', { x: 20, dy: 14 }, ['two'])
	]);
	const hiddenRect = mk('rect', { x: 500, y: 500, width: 10, height: 10, display: 'none' });
	const root = mk('svg', { width: 400, height: 200 },
			[mk('defs', {}, [mk('rect', { x: 900, y: 900, width: 1, height: 1 })]),
			 rect, circle, path, arcs, g, text, text2, lines, hiddenRect]);
	root.style.fontSize = '1rem';
	const div = mk('div', {}, [], 'http://www.w3.org/1999/xhtml');

	ok('getBBox rect', near(rect.getBBox(), 10, 20, 30, 40), fmt(rect.getBBox()));
	ok('getBBox circle', near(circle.getBBox(), 75, 75, 50, 50), fmt(circle.getBBox()));
	ok('getBBox path lines', near(path.getBBox(), 200, 20, 60, 40), fmt(path.getBBox()));
	ok('getBBox path arcs = circle', near(arcs.getBBox(), 300, 80, 40, 40), fmt(arcs.getBBox()));
	ok('getBBox g excludes its own transform', near(g.getBBox(), 0, 0, 60, 70), fmt(g.getBBox()));
	/* 0.875rem of 16 = 14px; "Mbps" = 4 * 7 = 28 wide, centred on 200;
	 * ascent 0.91 and descent 0.21 of 14. */
	ok('getBBox text middle-anchored, rem size',
	   near(text.getBBox(), 186, 150 - 12.74, 28, 15.68), fmt(text.getBBox()));
	ok('getBBox text start-anchored, inherits 1rem',
	   near(text2.getBBox(), 20, 180 - 14.56, 64, 17.92), fmt(text2.getBBox()));
	ok('getBBox text tspan lines stack by dy',
	   near(lines.getBBox(), 20, 190 - 14.56, 64, 14 + 17.92), fmt(lines.getBBox()));
	/* root: children with their transforms, defs and display:none left out */
	ok('getBBox svg root unions children, skips defs and hidden',
	   near(root.getBBox(), 10, 20, 330, 207.36 - 20), fmt(root.getBBox()));
	ok('getComputedTextLength', text2.getComputedTextLength() === 64,
	   text2.getComputedTextLength());
	ok('getSubStringLength(0,3)', text2.getSubStringLength(0, 3) === 24,
	   text2.getSubStringLength(0, 3));
	ok('getNumberOfChars', text2.getNumberOfChars() === 8, text2.getNumberOfChars());
	ok('div.getBBox stays undefined', div.getBBox === undefined, typeof div.getBBox);
	ok('getBBox never answers NaN',
	   [rect, text, root, mk('path', { d: 'garbage' }), mk('g')].every(e => {
		   const b = e.getBBox();
		   return [b.x, b.y, b.width, b.height].every(Number.isFinite);
	   }));
}

/* Web Animations, as brave.com's <details> accordion drives them
 * (js/4-details-summary-animation.js, verbatim logic): animate() must hand
 * the object back BEFORE finishing, because onfinish is assigned only
 * afterwards -- and that onfinish is what flips `open` and clears the pinned
 * inline height. A finish that never fires left every card on brave.com
 * stuck shut (2026-09-02). */
async function testWebAnimations(G) {
	const tick = () => new Promise((r) => setTimeout(r, 0));
	const el = new G.Element();
	el.open = false;
	el.style = { height: '' };
	el.offsetHeight = 40;
	const summary = { offsetHeight: 40 };
	const content = { offsetHeight: 200 };

	ok('Element.prototype.animate defined',
	   typeof G.Element.prototype.animate === 'function');
	ok('Element.prototype.getAnimations returns []',
	   Array.isArray(el.getAnimations()) && el.getAnimations().length === 0);

	/* The site's class, with requestAnimationFrame as a macrotask. */
	const acc = {
		animation: null, isClosing: false, isExpanding: false,
		animateElement(from, to, done) {
			if (this.animation) this.animation.cancel();
			this.animation = el.animate({ height: [from, to] },
						    { duration: 100, easing: 'ease-out' });
			this.animation.onfinish = done;
			this.animation.oncancel = () => {
				this.isClosing = false; this.isExpanding = false;
			};
		},
		shrink() {
			this.isClosing = true;
			this.animateElement(el.offsetHeight + 'px',
					    summary.offsetHeight + 'px',
					    () => this.onAnimationFinish(false));
		},
		open() {
			el.style.height = el.offsetHeight + 'px';
			el.open = true;
			setTimeout(() => this.expand(), 0);
		},
		expand() {
			this.isExpanding = true;
			const h = (summary.offsetHeight + content.offsetHeight - 2) + 'px';
			this.animateElement(el.offsetHeight + 'px', h,
					    () => this.onAnimationFinish(true));
		},
		onAnimationFinish(open) {
			el.open = open; this.animation = null;
			this.isClosing = false; this.isExpanding = false;
			el.style.height = '';
		},
		onClick() {
			if (this.isClosing || !el.open) this.open();
			else if (this.isExpanding || el.open) this.shrink();
		}
	};

	acc.onClick();
	ok('open(): open set synchronously', el.open === true);
	ok('open(): height pinned', el.style.height === '40px');
	/* The finish is a microtask, so it has already run by the time an
	 * awaited timer resumes us; look at the object synchronously. */
	const probe = el.animate({ height: ['1px', '2px'] }, 100);
	ok('animate(): object returned before finishing',
	   probe.playState === 'running', probe.playState);
	await tick();		/* rAF -> expand() -> animate() -> finish */
	ok('onfinish fired: height cleared', el.style.height === '',
	   el.style.height);
	ok('onfinish fired: animation released', acc.animation === null);
	ok('onfinish fired: isExpanding reset', acc.isExpanding === false);

	acc.onClick();
	ok('shrink(): isClosing set', acc.isClosing === true);
	await tick();
	ok('shrink(): onfinish closed the element', el.open === false, el.open);
	ok('shrink(): isClosing reset', acc.isClosing === false);

	/* cancel() before the finish: oncancel, not onfinish, and .finished
	 * rejects rather than resolves. */
	let finished = 0, cancelled = 0, rejected = false;
	const a = el.animate({ opacity: [0, 1] }, 100);
	a.onfinish = () => finished++;
	a.oncancel = () => cancelled++;
	a.finished.then(() => {}, () => { rejected = true; });
	a.cancel();
	await tick();
	ok('cancel(): oncancel fired, onfinish did not',
	   cancelled === 1 && finished === 0, cancelled + '/' + finished);
	ok('cancel(): playState idle', a.playState === 'idle', a.playState);
	ok('cancel(): .finished rejected', rejected);

	/* addEventListener("finish") and .finished, the other two spellings. */
	let viaListener = 0, viaPromise = 0;
	const b = el.animate({ opacity: [0, 1] }, 100);
	b.addEventListener('finish', () => viaListener++);
	b.finished.then(() => viaPromise++);
	await tick();
	ok('finish listener and .finished both fire once',
	   viaListener === 1 && viaPromise === 1,
	   viaListener + '/' + viaPromise);
	b.addEventListener('finish', () => viaListener++);
	await tick();
	ok('finish listener attached late still fires', viaListener === 2,
	   viaListener);
	ok('Animation interface published', typeof G.Animation === 'function');
}

/* MutationObserver, on a stand-in node that counts listener traffic.
 *
 * The scenario is Alpine.js's mutateDom(): disconnect(), one DOM write,
 * observe() again for every [x-data] root -- 121 times inside Alpine.start()
 * on tomshardware.com, ~80 roots. The polyfill used to tear every listener
 * off and put it back per cycle (29k addEventListener + 29k
 * removeEventListener); now removal waits for a microtask and the
 * re-observe finds the listeners still there. */
async function testMutationObserver() {
	const G = loadPolyfill(['MutationObserver', 'MutationRecord']);
	const tick = () => new Promise(r => setTimeout(r, 0));

	ok('MutationObserver is the polyfill',
	   typeof G.MutationObserver === 'function' &&
	   typeof G.MutationRecord === 'function',
	   typeof G.MutationObserver);

	function fakeNode() {
		const n = {
			nodeType: 1, listeners: {}, adds: 0, removes: 0,
			previousSibling: null, nextSibling: null
		};

		n.addEventListener = function (type, fn) {
			n.adds++;
			(n.listeners[type] || (n.listeners[type] = [])).push(fn);
		};
		n.removeEventListener = function (type, fn) {
			const l = n.listeners[type] || [];
			const i = l.indexOf(fn);

			n.removes++;
			if (i >= 0) l.splice(i, 1);
		};
		n.attached = function () {
			return Object.keys(n.listeners)
				.filter(t => n.listeners[t].length > 0).length;
		};
		n.dispatch = function (evt) {
			(n.listeners[evt.type] || []).slice()
				.forEach(fn => fn(evt));
		};
		return n;
	}

	const attr = (node, name) => ({
		type: 'DOMAttrModified', target: node, attrName: name,
		attrChange: 1, prevValue: 'old'
	});
	const opts = {
		subtree: true, childList: true, attributes: true,
		attributeOldValue: true
	};

	/* 1. observe() then a mutation in the same turn: the record arrives. */
	let got = [];
	const root = fakeNode();
	const mo = new G.MutationObserver(recs => { got = got.concat(recs); });

	mo.observe(root, opts);
	ok('observe() attaches its listeners at once',
	   root.adds === 3 && root.attached() === 3,
	   root.adds + '/' + root.attached());
	root.dispatch(attr(root, 'class'));
	ok('no delivery inside the turn', got.length === 0, got.length);
	await tick();
	ok('a mutation right after observe() is recorded',
	   got.length === 1 && got[0].type === 'attributes' &&
	   got[0].attributeName === 'class' && got[0].oldValue === 'old',
	   JSON.stringify(got.map(r => r.type + ':' + r.attributeName)));

	/* 2. The Alpine churn: disconnect + re-observe, many roots, many
	 * cycles, all inside one turn. No listener may move. */
	const roots = [];
	for (let i = 0; i < 80; i++) roots.push(fakeNode());
	const alpine = new G.MutationObserver(() => {});

	roots.forEach(r => alpine.observe(r, opts));
	const addsAfterFirst = roots.reduce((a, r) => a + r.adds, 0);
	for (let cycle = 0; cycle < 121; cycle++) {
		alpine.takeRecords();
		alpine.disconnect();
		roots.forEach(r => alpine.observe(r, opts));
	}
	let adds = roots.reduce((a, r) => a + r.adds, 0);
	let removes = roots.reduce((a, r) => a + r.removes, 0);
	ok('121 disconnect/observe cycles add no listener',
	   adds === addsAfterFirst && addsAfterFirst === 80 * 3,
	   adds + ' vs ' + addsAfterFirst);
	ok('...and remove none', removes === 0, removes);
	await tick();
	removes = roots.reduce((a, r) => a + r.removes, 0);
	ok('the deferred trim finds nothing surplus', removes === 0, removes);

	/* Records still flow after the churn. */
	got = [];
	const alpine2 = new G.MutationObserver(recs => { got = got.concat(recs); });
	alpine2.observe(roots[5], { attributes: true });
	roots[5].dispatch(attr(roots[5], 'x-show'));
	await tick();
	ok('a root re-observed 121 times still reports',
	   got.length === 1 && got[0].attributeName === 'x-show', got.length);

	/* 3. A mutation between disconnect() and the trim records nothing:
	 * the listener is still attached but has no registration to serve. */
	got = [];
	alpine2.disconnect();
	ok('disconnect() leaves the listener in place for the rest of the turn',
	   roots[5].attached() >= 1, roots[5].attached());
	roots[5].dispatch(attr(roots[5], 'x-show'));
	await tick();
	ok('...but records nothing for it', got.length === 0, got.length);

	/* 4. A disconnect that is NOT followed by observe() releases the
	 * listeners at the microtask, and the target is forgotten: observing
	 * it again attaches afresh. */
	const lone = fakeNode();
	const solo = new G.MutationObserver(() => {});

	solo.observe(lone, opts);
	solo.disconnect();
	ok('listeners survive to the end of the turn', lone.attached() === 3,
	   lone.attached());
	await tick();
	ok('the trim removes them', lone.attached() === 0 && lone.removes === 3,
	   lone.attached() + '/' + lone.removes);
	solo.observe(lone, { childList: true });
	ok('re-observing a trimmed target attaches again',
	   lone.adds === 5 && lone.attached() === 2,
	   lone.adds + '/' + lone.attached());

	/* 5. Two observers on one target: dropping one keeps the other's
	 * listeners, and narrowing the options trims only the surplus. */
	const shared = fakeNode();
	const a = new G.MutationObserver(() => {});
	const b = new G.MutationObserver(() => {});

	a.observe(shared, { attributes: true });
	b.observe(shared, { childList: true });
	ok('two observers, three listeners', shared.attached() === 3,
	   shared.attached());
	b.disconnect();
	await tick();
	ok('dropping one keeps the other\'s listener',
	   shared.attached() === 1 && !!shared.listeners.DOMAttrModified &&
	   shared.listeners.DOMAttrModified.length === 1,
	   shared.attached());
	got = [];
	const c = new G.MutationObserver(recs => { got = got.concat(recs); });
	c.observe(shared, { attributes: true });
	shared.dispatch(attr(shared, 'id'));
	await tick();
	ok('the surviving registration still reports',
	   got.length === 1 && got[0].attributeName === 'id', got.length);

	/* 6. Re-observing the SAME target with different options replaces the
	 * registration -- and the wanted-event set is cached on it as a
	 * bitmask, so this is the path where a stale one would show. Widening
	 * must attach at once (observe() then mutate in the same turn is the
	 * whole contract); narrowing trims at the microtask like any other
	 * removal. */
	const widen = fakeNode();
	const w = new G.MutationObserver(() => {});

	w.observe(widen, { attributes: true });
	ok('one option, one listener',
	   widen.attached() === 1 && widen.adds === 1,
	   widen.attached() + '/' + widen.adds);
	w.observe(widen, { attributes: true, childList: true });
	ok('re-observing wider attaches the new events at once',
	   widen.attached() === 3 && widen.adds === 3,
	   widen.attached() + '/' + widen.adds);
	w.observe(widen, { childList: true });
	await tick();
	ok('...and re-observing narrower trims the surplus',
	   widen.attached() === 2 &&
	   (widen.listeners.DOMAttrModified || []).length === 0,
	   widen.attached() + '/' + widen.removes);
}

/* The editing default actions: typing into a contenteditable region, and the
 * copy/cut/paste events a page answers.
 *
 * A stand-in DOM rather than the real one, because what is under test is the
 * decision the keydown handler makes -- insert here, fire that, consume the
 * key or leave it to the core -- and every one of those is visible from a
 * dozen fake nodes. The document has to be in the sandbox BEFORE the file
 * runs: the section captures it at load. */
function fakeEditingDOM() {
	function makeNode(nodeType) {
		return {
			nodeType, childNodes: [], parentNode: null, _ls: {},
			addEventListener(t, fn) {
				(this._ls[t] = this._ls[t] || []).push(fn);
			},
			dispatchEvent(ev) { return dispatch(this, ev); }
		};
	}

	function dispatch(target, ev) {
		const path = [];

		for (let n = target; n; n = n.parentNode) path.push(n);
		ev.target = target;
		for (const n of path) {
			for (const fn of (n._ls[ev.type] || [])) fn.call(n, ev);
		}
		return !ev.defaultPrevented;
	}

	function createEvent() {
		return {
			type: '', bubbles: false, cancelable: false,
			defaultPrevented: false,
			initEvent(t, b, c) {
				this.type = String(t);
				this.bubbles = !!b;
				this.cancelable = !!c;
			},
			preventDefault() {
				if (this.cancelable) this.defaultPrevented = true;
			},
			stopPropagation() { }
		};
	}

	function text(data) {
		const t = makeNode(3);

		t.data = String(data);
		t.insertData = (off, s) => {
			t.data = t.data.slice(0, off) + s + t.data.slice(off);
		};
		t.deleteData = (off, n) => {
			t.data = t.data.slice(0, off) + t.data.slice(off + n);
		};
		return t;
	}

	function elem(tag) {
		const e = makeNode(1);

		e.tagName = tag;
		e.isContentEditable = false;
		e.insertBefore = (n, ref) => {
			const i = ref ? e.childNodes.indexOf(ref)
				      : e.childNodes.length;

			e.childNodes.splice(i, 0, n);
			n.parentNode = e;
			return n;
		};
		e.append = (n) => e.insertBefore(n, null);
		return e;
	}

	const doc = makeNode(9);

	doc.createEvent = createEvent;
	doc.createTextNode = text;
	doc.body = elem('BODY');
	doc.body.parentNode = doc;
	doc.activeElement = null;
	doc.copied = null;
	doc.execCommand = (cmd, ui, value) => {
		if (cmd !== 'copy') return false;
		doc.copied = value;
		return true;
	};

	let range = null;

	function mkRange(sn, so, en, eo) {
		return {
			startContainer: sn, startOffset: so,
			endContainer: en, endOffset: eo,
			get collapsed() {
				return this.startContainer === this.endContainer &&
					this.startOffset === this.endOffset;
			},
			deleteContents() {
				if (this.startContainer === this.endContainer &&
				    this.startContainer.nodeType === 3) {
					this.startContainer.deleteData(this.startOffset,
						this.endOffset - this.startOffset);
				}
				this.endContainer = this.startContainer;
				this.endOffset = this.startOffset;
			},
			collapse(toStart) {
				if (toStart) {
					this.endContainer = this.startContainer;
					this.endOffset = this.startOffset;
				} else {
					this.startContainer = this.endContainer;
					this.startOffset = this.endOffset;
				}
			}
		};
	}

	const selection = {
		get rangeCount() { return range === null ? 0 : 1; },
		getRangeAt() { return range; },
		collapse(node, off) { range = mkRange(node, off, node, off); },
		set(sn, so, en, eo) { range = mkRange(sn, so, en, eo); },
		clear() { range = null; },
		where() {
			return range === null ? null :
				[range.startContainer, range.startOffset];
		}
	};

	return { doc, elem, text, selection };
}

function testEditing() {
	const dom = fakeEditingDOM();
	/* the default-action handler sits on the global, after the page's */
	const gls = {};
	const G = loadPolyfill([], {
		document: dom.doc,
		addEventListener: (t, fn) => { (gls[t] = gls[t] || []).push(fn); },
		__nsClipboardText: () => 'PASTED'
	});

	G.getSelection = () => dom.selection;

	const keydown = (gls.keydown || [])[0];

	ok('the editing section installed its keydown handler',
	   typeof keydown === 'function', typeof keydown);
	if (typeof keydown !== 'function') return;

	/* <div contenteditable> containing the text "hell". */
	const host = dom.elem('DIV');
	const line = dom.text('hell');

	host.isContentEditable = true;
	host.parentNode = dom.doc.body;
	dom.doc.body.childNodes.push(host);
	host.insertBefore(line, null);
	dom.doc.activeElement = host;

	const key = (k, mods) => {
		const ev = Object.assign({
			key: k, ctrlKey: false, metaKey: false, altKey: false,
			shiftKey: false, defaultPrevented: false,
			preventDefault() { this.defaultPrevented = true; }
		}, mods || {});

		keydown(ev);
		return ev;
	};

	/* 1. A character key inserts at the caret and moves it on. */
	dom.selection.collapse(line, 4);
	let ev = key('o');

	ok('a character key inserts at the caret', line.data === 'hello',
	   line.data);
	ok('...and consumes the key', ev.defaultPrevented === true,
	   ev.defaultPrevented);
	ok('...and leaves the caret after it',
	   dom.selection.where()[1] === 5, dom.selection.where()[1]);

	/* 2. The insertion is announced, before and after. */
	const seen = [];

	host.addEventListener('beforeinput', (e) =>
		seen.push('before:' + e.inputType + ':' + e.data));
	host.addEventListener('input', (e) =>
		seen.push('input:' + e.inputType + ':' + e.data));
	key('!');
	ok('beforeinput then input, both naming the insertion',
	   seen.join(' ') === 'before:insertText:! input:insertText:!',
	   seen.join(' '));

	/* 3. A cancelled beforeinput stops the edit but still eats the key. */
	host._ls.beforeinput = [(e) => e.preventDefault()];
	const before = line.data;

	ev = key('X');
	ok('a cancelled beforeinput inserts nothing', line.data === before,
	   line.data);
	ok('...and the key is still consumed', ev.defaultPrevented === true,
	   ev.defaultPrevented);
	host._ls.beforeinput = [];
	host._ls.input = [];

	/* 4. Backspace deletes the character before the caret; a Backspace
	 *    at the start of a text node is left to the page. */
	dom.selection.collapse(line, 5);
	key('Backspace');
	ok('Backspace deletes the character before the caret',
	   line.data === 'hell!', line.data);
	dom.selection.collapse(line, 0);
	ev = key('Backspace');
	ok('Backspace at the start of the node is left unhandled',
	   ev.defaultPrevented === false && line.data === 'hell!', line.data);

	/* 5. A selection is replaced rather than inserted into. */
	dom.selection.set(line, 0, line, 4);
	key('y');
	ok('typing over a selection replaces it', line.data === 'y!',
	   line.data);

	/* 6. No editable focus: the key is not ours. */
	dom.doc.activeElement = dom.doc.body;
	ev = key('z');
	ok('a key outside an editable region is left alone',
	   ev.defaultPrevented === false && line.data === 'y!', line.data);
	dom.doc.activeElement = host;

	/* 7. Ctrl+C with a page handler: what it puts on clipboardData is
	 *    what gets copied, and the core must not also copy. */
	const copies = [];

	host.addEventListener('copy', (e) => {
		copies.push(typeof e.clipboardData);
		e.clipboardData.clearData();
		e.clipboardData.setData('text/plain', 'from the page');
		e.preventDefault();
	});
	ev = key('c', { ctrlKey: true });
	ok('a copy event reaches the page with a clipboardData',
	   copies.join() === 'object', copies.join());
	ok('...and what it set is what was copied',
	   dom.doc.copied === 'from the page', dom.doc.copied);
	ok('...and the key is consumed', ev.defaultPrevented === true,
	   ev.defaultPrevented);

	/* 8. Ctrl+C with nobody listening stays the core's business. */
	host._ls.copy = [];
	dom.doc.copied = null;
	ev = key('c', { ctrlKey: true });
	ok('an unanswered copy is left to the core',
	   ev.defaultPrevented === false && dom.doc.copied === null,
	   dom.doc.copied);

	/* 9. Ctrl+V hands the system clipboard to the page. */
	let pasted = null;

	host.addEventListener('paste', (e) => {
		pasted = e.clipboardData.getData('text/plain');
		e.preventDefault();
	});
	ev = key('v', { ctrlKey: true });
	ok('a paste event carries the system clipboard', pasted === 'PASTED',
	   pasted);
	ok('...and the key is consumed', ev.defaultPrevented === true,
	   ev.defaultPrevented);

	/* 10. Ctrl+V with nobody listening pastes into the region itself. */
	host._ls.paste = [];
	dom.selection.collapse(line, 2);
	key('v', { ctrlKey: true });
	ok('an unanswered paste inserts the clipboard at the caret',
	   line.data === 'y!PASTED', line.data);

	/* 11. A keydown the page already cancelled is not acted on twice. */
	const held = line.data;

	ev = key('q', { defaultPrevented: true });
	ok('a cancelled keydown inserts nothing', line.data === held,
	   line.data);
}

/* ProgressEvent: github's and ebay's fetch shims build one to re-dispatch. */
function testProgressEvent(G) {
	ok('ProgressEvent is a constructor',
	   typeof G.ProgressEvent === 'function', typeof G.ProgressEvent);

	const e = new G.ProgressEvent('progress',
				      { lengthComputable: true, loaded: 12,
					total: 40, bubbles: true });

	ok('...type comes from the argument', e.type === 'progress', e.type);
	ok('...lengthComputable', e.lengthComputable === true,
	   e.lengthComputable);
	ok('...loaded and total', e.loaded === 12 && e.total === 40,
	   e.loaded + '/' + e.total);
	ok('...bubbles from the init dictionary', e.bubbles === true, e.bubbles);

	const bare = new G.ProgressEvent('load');

	ok('...an omitted init leaves the spec defaults',
	   bare.lengthComputable === false && bare.loaded === 0 &&
	   bare.total === 0,
	   bare.lengthComputable + ' ' + bare.loaded + ' ' + bare.total);
	ok('...and it is not cancelable by default',
	   bare.cancelable === false, bare.cancelable);

	/* The prototype chain is what EventTarget::dispatchEvent walks
	 * (dukky_instanceof), so an event that is not an Event cannot be
	 * dispatched at all -- silently, which is how the ProgressEvent
	 * re-dispatch in github's fetch shim went missing. */
	ok('...it is an Event', bare instanceof G.Event, false);
	ok('...and still its own class', bare instanceof G.ProgressEvent,
	   false);
	ok('...preventDefault is inherited',
	   typeof bare.preventDefault === 'function',
	   typeof bare.preventDefault);
	ok('...and a MessageEvent is an Event too',
	   new G.MessageEvent('message', { data: 1 }) instanceof G.Event,
	   false);
}

/* FontFace: duolingo's bootstrap does document.fonts.add(new FontFace(...)). */
function testFontFace(G) {
	ok('FontFace is a constructor',
	   typeof G.FontFace === 'function', typeof G.FontFace);

	let threw = false;

	try { new G.FontFace('din'); } catch (e) { threw = true; }
	ok('...it requires two arguments', threw, threw);

	const f = new G.FontFace('din', 'url(/din.woff2)',
				 { weight: '700', display: 'swap' });

	ok('...family is reflected', f.family === 'din', f.family);
	ok('...given descriptors are reflected',
	   f.weight === '700' && f.display === 'swap',
	   f.weight + ' ' + f.display);
	ok('...omitted descriptors take their defaults',
	   f.style === 'normal' && f.stretch === 'normal' &&
	   f.unicodeRange === 'U+0-10FFFF',
	   f.style + ' ' + f.stretch + ' ' + f.unicodeRange);
	ok('...status starts unloaded', f.status === 'unloaded', f.status);

	return f.load().then((got) => {
		ok('...load() resolves with the face itself', got === f, got);
		ok('...and flips status to loaded', f.status === 'loaded',
		   f.status);
		return f.loaded;
	}).then((got) => {
		ok('...`loaded` is the same settled promise', got === f, got);

		/* A binary source is the other constructor form: the page
		 * already holds the font, so nothing is fetched. */
		const bin = new G.FontFace('din', new ArrayBuffer(4));

		return bin.loaded.then((g) => {
			ok('...an ArrayBuffer source loads too', g === bin, g);
		});
	});
}

/* XPath: document.evaluate() over a hand-built DOM.
 *
 * The sandbox has no DOM, so the fixture below is one -- just enough of the
 * Node interface for the engine to walk: parentNode/firstChild/nextSibling/
 * previousSibling, attributes, localName/nodeName/namespaceURI, nodeValue,
 * textContent and getElementById. The engine reaches for nothing else, which
 * is the point of building it that way.
 */
function testXPath(G) {
	const HTML = 'http://www.w3.org/1999/xhtml';
	const SVG = 'http://www.w3.org/2000/svg';

	const doc = Object.create(G.Document.prototype);
	const byId = Object.create(null);

	function attr(name, value, owner) {
		return {
			nodeType: 2, nodeName: name, localName: name,
			namespaceURI: null, name, value, nodeValue: value,
			ownerElement: owner, ownerDocument: doc
		};
	}

	/* `upper` builds a node the way a DOM that reports only nodeName would,
	 * which is the fallback path in the name test. */
	function el(name, attrs, kids, opts) {
		const o = opts || {};
		const node = {
			nodeType: 1,
			nodeName: o.upper ? name.toUpperCase() : name,
			namespaceURI: o.ns || HTML,
			parentNode: null, firstChild: null, lastChild: null,
			nextSibling: null, previousSibling: null,
			ownerDocument: doc,
			attributes: [],
			getAttribute(n) {
				const a = this.attributes.find((x) => x.name === n);
				return a ? a.value : null;
			},
			get textContent() {
				let s = '';
				for (let c = this.firstChild; c; c = c.nextSibling) {
					s += c.nodeType === 1 ? c.textContent :
						(c.nodeType === 8 ? '' : c.nodeValue);
				}
				return s;
			}
		};

		node.localName = name;
		if (o.upper) node.nodeName = name.toUpperCase();
		for (const k of Object.keys(attrs || {})) {
			node.attributes.push(attr(k, String(attrs[k]), node));
			if (k === 'id') byId[String(attrs[k])] = node;
		}
		append(node, kids || []);
		return node;
	}

	function txt(s) {
		return { nodeType: 3, nodeName: '#text', nodeValue: s, data: s,
			 parentNode: null, firstChild: null, nextSibling: null,
			 previousSibling: null, ownerDocument: doc };
	}

	function comment(s) {
		return { nodeType: 8, nodeName: '#comment', nodeValue: s,
			 parentNode: null, firstChild: null, nextSibling: null,
			 previousSibling: null, ownerDocument: doc };
	}

	function append(parent, kids) {
		let prev = null;
		for (const k of kids) {
			k.parentNode = parent;
			k.previousSibling = prev;
			if (prev) prev.nextSibling = k; else parent.firstChild = k;
			prev = k;
		}
		parent.lastChild = prev;
		return parent;
	}

	const li = (t, cls) => el('li', cls ? { class: cls } : {}, [txt(t)]);

	const list = el('ul', { id: 'list' },
			[li('one', 'a'), li('two'), li('three', 'a')]);
	const svg = el('svg', {},
		       [el('circle', { r: '4' }, [], { ns: SVG }),
			el('clipPath', {}, [], { ns: SVG })],
		       { ns: SVG });
	const svgres = (p) => (p === 's' ? SVG : null);
	const body = el('body', {}, [
		el('h1', {}, [txt('  Title   here ')]),
		el('div', { id: 'main', class: 'box' }, [
			el('p', {}, [txt('first')]),
			comment('skip me'),
			el('p', { class: 'last' }, [txt('second')]),
			el('a', { href: 'https://foo.example/x' }, [txt('link')])
		]),
		list,
		el('div', { id: 'shouty' }, [txt('upper')], { upper: true }),
		svg
	]);
	const html = el('html', {}, [el('head', {}, []), body]);

	doc.nodeType = 9;
	doc.nodeName = '#document';
	doc.ownerDocument = null;
	doc.parentNode = null;
	doc.documentElement = html;
	doc.getElementById = (id) => byId[id] || null;
	append(doc, [html]);

	const ANY = 0;
	const R = G.XPathResult;

	ok('XPathResult exists with its constants',
	   typeof R === 'function' && R.FIRST_ORDERED_NODE_TYPE === 9 &&
	   R.ORDERED_NODE_SNAPSHOT_TYPE === 7, typeof R);
	ok('...and the constants are on the prototype too',
	   R.prototype.NUMBER_TYPE === 1, R.prototype.NUMBER_TYPE);
	ok('document.evaluate is a function',
	   typeof doc.evaluate === 'function', typeof doc.evaluate);

	/* Collect a node-set through the iterator, which is what ANY_TYPE
	 * hands back for a path. */
	function nodes(expr, ctx, resolver) {
		const r = doc.evaluate(expr, ctx || doc, resolver || null, ANY,
				       null);
		const out = [];
		let n;

		while ((n = r.iterateNext()) !== null) out.push(n);
		return out;
	}
	const names = (expr, ctx, res) =>
		nodes(expr, ctx, res).map((n) => n.nodeName).join(',');
	const texts = (expr, ctx) =>
		nodes(expr, ctx).map((n) => (n.nodeType === 2 ? n.value :
					     (n.textContent ?? n.nodeValue)))
			.join('|');

	ok('//p finds both paragraphs', texts('//p') === 'first|second',
	   texts('//p'));
	ok('an absolute path walks from the document',
	   names('/html/body/ul') === 'ul', names('/html/body/ul'));
	ok('a relative path is rooted at the context node',
	   texts('li', list) === 'one|two|three', texts('li', list));
	ok('* is a wildcard here, not multiplication',
	   names('/html/body/ul/*') === 'li,li,li',
	   names('/html/body/ul/*'));

	ok('a positional predicate is 1-based',
	   texts('//li[2]') === 'two', texts('//li[2]'));
	ok('last() is the final node of the axis',
	   texts('//li[last()]') === 'three', texts('//li[last()]'));
	ok('position() reads the same as the index',
	   texts('//li[position()=1]') === 'one',
	   texts('//li[position()=1]'));
	ok('a predicate on an attribute',
	   texts('//li[@class="a"]') === 'one|three',
	   texts('//li[@class="a"]'));
	ok('@attr selects attribute nodes',
	   texts('//a/@href') === 'https://foo.example/x',
	   texts('//a/@href'));
	ok('an existence test on an attribute',
	   names('//div[@class]') === 'div', names('//div[@class]'));
	ok('stacked predicates both apply',
	   texts('//li[@class="a"][2]') === 'three',
	   texts('//li[@class="a"][2]'));

	ok('// after a step still descends',
	   names('/html//a') === 'a', names('/html//a'));
	ok('.. is the parent axis',
	   names('//a/..') === 'div', names('//a/..'));
	ok('. is self',
	   names('//ul/.') === 'ul', names('//ul/.'));

	ok('ancestor:: counts outwards from the node',
	   names('ancestor::*[1]', list) === 'body',
	   names('ancestor::*[1]', list));
	ok('ancestor-or-self:: includes the node',
	   names('ancestor-or-self::*', list) === 'html,body,ul',
	   names('ancestor-or-self::*', list));
	ok('following-sibling::',
	   texts('following-sibling::li', list.firstChild) === 'two|three',
	   texts('following-sibling::li', list.firstChild));
	ok('preceding-sibling::',
	   texts('preceding-sibling::li', list.lastChild) === 'one|two',
	   texts('preceding-sibling::li', list.lastChild));
	ok('following:: skips the subtree',
	   names('following::li', body.firstChild) === 'li,li,li',
	   names('following::li', body.firstChild));
	ok('preceding:: excludes ancestors',
	   names('preceding::h1', list) === 'h1',
	   names('preceding::h1', list));
	ok('...and really does exclude them',
	   names('preceding::body', list) === '',
	   names('preceding::body', list));

	ok('text() selects text nodes',
	   texts('//a/text()') === 'link', texts('//a/text()'));
	ok('comment() selects comments',
	   nodes('//comment()').length === 1, nodes('//comment()').length);
	ok('node() takes everything',
	   nodes('/html/body/div[1]/node()').length === 4,
	   nodes('/html/body/div[1]/node()').length);

	const num = (e, r) => doc.evaluate(e, doc, r || null, 1, null)
		.numberValue;
	const str = (e, r) => doc.evaluate(e, doc, r || null, 2, null)
		.stringValue;
	const bool = (e, r) => doc.evaluate(e, doc, r || null, 3, null)
		.booleanValue;

	ok('count()', num('count(//li)') === 3, num('count(//li)'));
	ok('string-length() over a node-set',
	   num('string-length(//a)') === 4, num('string-length(//a)'));
	ok('normalize-space() squeezes and trims',
	   str('normalize-space(//h1)') === 'Title here',
	   JSON.stringify(str('normalize-space(//h1)')));
	ok('contains()', bool('contains(//a/@href,"foo.example")'),
	   bool('contains(//a/@href,"foo.example")'));
	ok('starts-with()', bool('starts-with(//a/@href,"https:")'),
	   bool('starts-with(//a/@href,"https:")'));
	ok('substring() clamps both ends the spec\'s way',
	   str('substring("12345",0,3)') === '12',
	   str('substring("12345",0,3)'));
	ok('substring() with one argument',
	   str('substring("12345",2)') === '2345',
	   str('substring("12345",2)'));
	ok('translate()', str('translate("bar","abc","ABC")') === 'BAr',
	   str('translate("bar","abc","ABC")'));
	ok('round() takes the half upwards, negatives included',
	   num('round(-1.5)') === -1 && num('round(2.5)') === 3,
	   num('round(-1.5)') + ' ' + num('round(2.5)'));
	ok('sum() over a node-set',
	   num('sum(//s:circle/@r)', svgres) === 4,
	   num('sum(//s:circle/@r)', svgres));
	ok('concat()', str('concat("a","b","c")') === 'abc',
	   str('concat("a","b","c")'));
	ok('not() and boolean()', bool('not(//nothing)'), bool('not(//nothing)'));
	ok('id()', names('id("main")') === 'div', names('id("main")'));
	/* name() is the QName, not nodeName: HTML upper-cases the latter and
	 * Chrome answers `ul` either way. The shouty div carries the two
	 * apart, so check it there as well. */
	ok('local-name() and name()',
	   str('local-name(//ul)') === 'ul' && str('name(//ul)') === 'ul',
	   str('local-name(//ul)') + ' ' + str('name(//ul)'));
	ok('...and name() is not nodeName',
	   str('name(//div[@id="shouty"])') === 'div',
	   str('name(//div[@id="shouty"])'));
	ok('...nor is local-name()',
	   str('local-name(//div[@id="shouty"])') === 'div',
	   str('local-name(//div[@id="shouty"])'));

	ok('div is the operator here, not an element name',
	   num('6 div 2') === 3, num('6 div 2'));
	ok('mod', num('7 mod 3') === 1, num('7 mod 3'));
	ok('* is multiplication after an operand',
	   num('3 * 4') === 12, num('3 * 4'));
	ok('and/or after an operand are operators',
	   bool('1=1 and 2=2') && bool('1=2 or 2=2'), bool('1=1 and 2=2'));
	ok('unary minus', num('-3 + 1') === -2, num('-3 + 1'));

	ok('a node-set compares existentially',
	   bool('//li = "two"'), bool('//li = "two"'));
	ok('...and != is not the negation of =',
	   bool('//li != "two"'), bool('//li != "two"'));
	ok('a numeric comparison coerces the node-set',
	   bool('//s:circle/@r > 3', svgres),
	   bool('//s:circle/@r > 3', svgres));

	ok('| unions and de-duplicates',
	   names('//a | //ul | //a') === 'a,ul',
	   names('//a | //ul | //a'));

	/* The document-order rule: the union above must come back in tree
	 * order regardless of the order the operands produced. */
	ok('...in document order',
	   names('//ul | //h1') === 'h1,ul', names('//ul | //h1'));

	ok('a path never yields the same node twice',
	   nodes('//div//p | //p').length === 2,
	   nodes('//div//p | //p').length);

	/* Name tests are case-sensitive against localName. Element.bnd
	 * lowercases that for HTML and leaves it verbatim for SVG, so `//DIV`
	 * finds nothing while `//svg:clipPath` keeps its camel case. */
	ok('a lower-case test matches the HTML element',
	   names('//div[@id="shouty"]') === 'DIV',
	   names('//div[@id="shouty"]'));
	ok('...and so does the upper-case spelling: HTML tests ignore case',
	   names('//DIV') === 'div,DIV', names('//DIV'));
	ok('an unprefixed test never reaches into SVG',
	   names('//circle') === '' && names('//clipPath') === '',
	   names('//circle') + '/' + names('//clipPath'));
	ok('an SVG name keeps its case',
	   names('//s:clipPath', doc, svgres) === 'clipPath',
	   names('//s:clipPath', doc, svgres));
	ok('...so the lower-cased spelling misses it',
	   names('//s:clippath', doc, svgres) === '',
	   names('//s:clippath', doc, svgres));

	/* Namespaces. Without a resolver a prefixed test is an error; with
	 * one it filters on the URI. */
	const res = doc.createNSResolver(svg);

	ok('createNSResolver reads xmlns off the tree or falls back',
	   typeof res.lookupNamespaceURI === 'function',
	   typeof res.lookupNamespaceURI);
	ok('a prefixed test filters by namespace',
	   names('//s:circle', doc, (p) => (p === 's' ? SVG : null)) ===
	   'circle',
	   names('//s:circle', doc, (p) => (p === 's' ? SVG : null)));
	ok('...and the wrong namespace matches nothing',
	   names('//s:circle', doc, (p) => (p === 's' ? HTML : null)) === '',
	   names('//s:circle', doc, (p) => (p === 's' ? HTML : null)));
	ok('an unresolvable prefix throws',
	   (() => {
		   try { nodes('//s:circle'); return false; }
		   catch (e) { return true; }
	   })(), 'no throw');

	/* Result types. */
	const snap = doc.evaluate('//li', doc, null, 7, null);

	ok('a snapshot reports its length',
	   snap.snapshotLength === 3, snap.snapshotLength);
	ok('...and indexes',
	   snap.snapshotItem(1).textContent === 'two',
	   snap.snapshotItem(1).textContent);
	ok('...and answers null past the end',
	   snap.snapshotItem(9) === null, snap.snapshotItem(9));

	const first = doc.evaluate('//li', doc, null, 9, null);

	ok('FIRST_ORDERED_NODE_TYPE gives the first in document order',
	   first.singleNodeValue.textContent === 'one',
	   first.singleNodeValue.textContent);
	ok('...and null when nothing matched',
	   doc.evaluate('//nope', doc, null, 9, null).singleNodeValue === null,
	   'not null');

	ok('reading the wrong accessor throws',
	   (() => {
		   try { return snap.numberValue === undefined; }
		   catch (e) { return e.name === 'TypeError'; }
	   })(), 'no throw');
	ok('asking for a node-set from a string expression throws',
	   (() => {
		   try { doc.evaluate('"x"', doc, null, 7, null); return false; }
		   catch (e) { return true; }
	   })(), 'no throw');

	ok('ANY_TYPE picks the type from the value',
	   doc.evaluate('1+1', doc, null, ANY, null).resultType === 1 &&
	   doc.evaluate('"s"', doc, null, ANY, null).resultType === 2 &&
	   doc.evaluate('//li', doc, null, ANY, null).resultType === 4,
	   doc.evaluate('1+1', doc, null, ANY, null).resultType);

	/* createExpression reports a syntax error at compile time, which is
	 * where a page that pre-compiles expects to catch it. */
	ok('a malformed expression throws',
	   (() => {
		   try { doc.createExpression('//['); return false; }
		   catch (e) { return true; }
	   })(), 'no throw');
	ok('a compiled expression evaluates',
	   doc.createExpression('count(//li)', null).evaluate(doc, 1)
		   .numberValue === 3,
	   doc.createExpression('count(//li)', null).evaluate(doc, 1)
		   .numberValue);
	ok('XPathEvaluator can be constructed and used',
	   new G.XPathEvaluator().evaluate('count(//p)', doc, null, 1, null)
		   .numberValue === 2,
	   new G.XPathEvaluator().evaluate('count(//p)', doc, null, 1, null)
		   .numberValue);

	/* The shape google maps actually writes. */
	ok('the google-maps idiom works end to end',
	   doc.evaluate('//div[@class="box"]//a', doc, null,
			R.FIRST_ORDERED_NODE_TYPE, null)
		   .singleNodeValue.textContent === 'link',
	   'no match');
}

/* ---- the gaps the 2026-09-04 sweep named ------------------------------
 *
 * Every one of these surfaced as a JSNAFN line ("<receiver>.<name> is not a
 * function") in the 138-site log sweep, and every one of them is reached
 * unguarded by the code that wants it, so the missing method is a TypeError
 * out of a wrapper rather than a feature the page does without.
 */
function testUrlCanParse(G) {
	ok('URL.canParse exists', typeof G.URL.canParse === 'function',
	   typeof G.URL.canParse);
	ok('...and answers true for a valid absolute URL',
	   G.URL.canParse('https://a.test/b') === true,
	   String(G.URL.canParse('https://a.test/b')));
	ok('...false for a relative one with no base',
	   G.URL.canParse('/b') === false, String(G.URL.canParse('/b')));
	ok('...and true for the same one WITH a base',
	   G.URL.canParse('/b', 'https://a.test/') === true,
	   String(G.URL.canParse('/b', 'https://a.test/')));
	ok('...without throwing on rubbish',
	   G.URL.canParse('%%%') === false, String(G.URL.canParse('%%%')));

	ok('URL.parse returns a URL', typeof G.URL.parse === 'function' &&
	   G.URL.parse('https://a.test/b').pathname === '/b',
	   String(typeof G.URL.parse));
	ok('...and null instead of throwing',
	   G.URL.parse('/b') === null, String(G.URL.parse('/b')));
}

async function testBlobStream(G) {
	const b = new G.Blob(['hi']);

	ok('Blob.prototype.stream exists',
	   typeof b.stream === 'function', typeof b.stream);

	const chunks = await drain(b.stream());
	const bytes = chunks.length ? Array.from(chunks[0]) : [];

	ok('...and streams the blob bytes',
	   bytes.length === 2 && bytes[0] === 104 && bytes[1] === 105,
	   JSON.stringify(bytes));

	const empty = await drain(new G.Blob([]).stream());

	ok('...an empty blob closes with no chunk', empty.length === 0,
	   String(empty.length));
}

async function testRequestBody(G) {
	const proto = G.Request.prototype;

	ok('Request has the Body mixin',
	   typeof proto.text === 'function' &&
	   typeof proto.json === 'function' &&
	   typeof proto.blob === 'function' &&
	   typeof proto.arrayBuffer === 'function' &&
	   typeof proto.formData === 'function',
	   [typeof proto.text, typeof proto.json, typeof proto.blob,
	    typeof proto.arrayBuffer, typeof proto.formData].join(','));

	const r = new G.Request('/x', { method: 'POST', body: '{"a":1}' });

	ok('bodyUsed starts false', r.bodyUsed === false, String(r.bodyUsed));
	ok('...text() reads the body back',
	   (await r.text()) === '{"a":1}', await r.text());
	ok('...and marks the body used', r.bodyUsed === true,
	   String(r.bodyUsed));

	const j = await new G.Request('/x', { method: 'POST',
					      body: '{"a":1}' }).json();

	ok('json() parses it', j && j.a === 1, JSON.stringify(j));

	const ab = await new G.Request('/x', { method: 'POST',
					       body: 'hi' }).arrayBuffer();

	ok('arrayBuffer() gives the bytes',
	   ab.byteLength === 2 && new Uint8Array(ab)[0] === 104,
	   String(ab.byteLength));

	const blob = await new G.Request('/x', {
		method: 'POST', body: 'hi',
		headers: { 'content-type': 'text/plain' } }).blob();

	ok('blob() gives a Blob with the request content-type',
	   blob.size === 2 && blob.type === 'text/plain',
	   blob.size + ',' + blob.type);

	/* An ArrayBuffer body -- the shape an upload wrapper reads back. */
	const buf = new Uint8Array([1, 2, 255]).buffer;
	const abBody = await new G.Request('/x', { method: 'POST',
						   body: buf }).arrayBuffer();

	ok('a binary body survives the round trip',
	   abBody.byteLength === 3 && new Uint8Array(abBody)[2] === 255,
	   JSON.stringify(Array.from(new Uint8Array(abBody))));

	const fd = await new G.Request('/x', {
		method: 'POST', body: 'a=1&b=two+words' }).formData();

	ok('formData() splits an urlencoded body',
	   fd.get('a') === '1' && fd.get('b') === 'two words',
	   fd.get('a') + ',' + fd.get('b'));

	/* No body at all: every reader answers the empty form, none throws. */
	ok('a GET with no body reads as empty',
	   (await new G.Request('/x').text()) === '', 'threw or non-empty');

	let bad = null;

	try { await proto.text.call({}); } catch (e) { bad = e; }
	ok('a foreign receiver is refused',
	   !!bad && bad.name === 'TypeError', String(bad));
}


const G = loadPolyfill();

testNumberFormat();
testNumberToLocaleString();
testDateTimeFormat();
testCssSupports();
testSvgGeometry();
await testEncodingStreams(G);
await testCompressionStreams(G);
await testCacheStorage(G);
await testResponseBinary(loadPolyfill(['Blob']));
testInterfaceNames(G);
await testPortTransfer(G);
await testHttpWorker();
await testBroadcastChannel(G);
await testWorker(G);
testDOMMatrix(G);
testTraversal(G);
/* tiktok.com (2026-09-06 autotest): its fetch wrapper walks
 *     n = e.headers.entries(); while ((t = n.next()) && ...)
 * by hand, and Headers.entries() answered an Array -- "Array.next is not a
 * function" out of every response, white page. keys/values/entries are
 * iterators (and the Headers is iterable) like FormData's. */
function testHeadersIterators(G) {
	const h = new G.Headers({ 'Content-Type': 'text/plain', 'X-A': '1' });
	const it = h.entries();
	ok('Headers.entries() has next()', typeof it.next === 'function',
	   typeof it.next);
	const first = it.next();
	ok('...and the first pair is lower-cased name + value',
	   first.done === false && first.value[0] === 'content-type' &&
		   first.value[1] === 'text/plain',
	   JSON.stringify(first));
	it.next();
	ok('...and it ends with done', it.next().done === true, 'not done');
	ok('Headers.keys() is an iterator',
	   typeof h.keys().next === 'function', typeof h.keys().next);
	ok('Headers is iterable', [...h].length === 2, String([...h].length));
}

testValidityState(G);
{
	/* The SVG surface, in the shape the guest has it: a prototype of its
	 * own for SVG-namespace nodes (see the svgProto option). */
	const SVGG = loadPolyfill(undefined, undefined, { svgProto: true });

	testCreateSVGRect(SVGG);
	testViewBox(SVGG);
	/* ...and the other arm, for a prototype table that has no SVGElement:
	 * the same methods, reached through the namespace-checking accessors
	 * on Element.prototype. */
	testCreateSVGRect(loadPolyfill(['SVGElement']));
}
testRequestIDL(G);
testUrlCanParse(G);
await testBlobStream(loadPolyfill(['Blob']));
await testRequestBody(loadPolyfill(['Blob', 'FormData']));
testPerformanceIface(G);
await testWebLocks(G);
await testOffscreenCanvas();
await testWebAnimations(G);
await testMutationObserver();
testEditing();
testProgressEvent(G);
await testFontFace(G);
testHeadersIterators(G);
await testIndexedDB();

console.log(fails ? '\n' + fails + ' FAILED' : '\nall passed');
process.exit(fails ? 1 : 0);
