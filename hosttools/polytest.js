/* Host harness: run polyfill.js against a fake window and exercise the new
 * sections (DOMRect, structuredClone, FileReader, EventSource). */
const fs = require('fs');
const vm = require('vm');

const SRC = require('path').join(__dirname,
	'../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/polyfill.js');
const src = fs.readFileSync(SRC, 'utf8');

/* A fake XHR that replays a canned SSE body in chunks. */
function makeXHRClass(chunks, statusCode) {
	const made = [];
	const C = class FakeXHR {
		constructor() {
			made.push(this);
			this.readyState = 0;
			this.status = 0;
			this.responseText = '';
			this.onreadystatechange = null;
			this._i = 0;
		}
		open(m, u) { this.readyState = 1; this._url = u; }
		setRequestHeader(k, v) { (this.headers ||= {})[k] = v; }
		send() {
			setTimeout(() => {
			this.status = statusCode;
			this.readyState = 2;
			if (this.onreadystatechange) this.onreadystatechange();
			const step = () => {
				if (this._aborted) return;
				if (this._i < chunks.length) {
					this.responseText += chunks[this._i++];
					this.readyState = 3;
					setTimeout(step, 30);
				} else {
					this.readyState = 4;
					if (this.onreadystatechange) this.onreadystatechange();
				}
			};
			setTimeout(step, 10);
			}, 1);
		}
		abort() { this._aborted = true; }
	};

	C.made = made;
	return C;
}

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
sandbox.TextDecoder = TextDecoder;
sandbox.TextEncoder = TextEncoder;
const StreamXHR = makeXHRClass(
	['retry: 50\n\n: hi\n\ndata: one\n\ndata: a\nda', 'ta: b\nid: 7\n\nevent: ping\ndata: {"n":1}\n\n'],
	200);
sandbox.XMLHttpRequest = StreamXHR;
/* Enough of the DOM for the top-of-file statements that run outside the
 * try/section machinery. */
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

/* A canvas whose 2D context records every call, so the Path2D section can
 * be watched replaying a path onto it. The methods are on the PROTOTYPE
 * because that is what the polyfill patches -- there is no
 * window.CanvasRenderingContext2D to reach for. */
class FakeCtx {
	constructor() { this.log = []; }
	_rec(name, args) { this.log.push(name + '(' + args.map(n =>
		typeof n === 'number' ? +n.toFixed(3) : String(n)).join(',') + ')'); }
}
for (const m of ['beginPath', 'closePath', 'moveTo', 'lineTo', 'rect', 'arc',
		 'arcTo', 'ellipse', 'quadraticCurveTo', 'bezierCurveTo',
		 'transform', 'save', 'restore', 'fill', 'stroke', 'clip']) {
	FakeCtx.prototype[m] = function (...args) { this._rec(m, args); };
}
FakeCtx.prototype.isPointInPath = function (...args) {
	this._rec('isPointInPath', args);
	return true;
};
sandbox.HTMLCanvasElement = class HTMLCanvasElement {
	getContext(type) {
		if (String(type) !== '2d') { return null; }
		if (!this._ctx) { this._ctx = new FakeCtx(); }
		return this._ctx;
	}
};
sandbox.__FakeCtx = FakeCtx;

/* Enough window plumbing for the observers: addEventListener with a real
 * dispatch, getComputedStyle, and the two engine hooks
 * (__nsLayoutNotify/__nsFirstPaintAgo) the polyfill drives them from. */
const listeners = {};
sandbox.addEventListener = (type, fn) => {
	(listeners[type] ||= []).push(fn);
};
sandbox.removeEventListener = (type, fn) => {
	const a = listeners[type] || [];
	const i = a.indexOf(fn);
	if (i >= 0) { a.splice(i, 1); }
};
sandbox.__fire = (type) => { (listeners[type] || []).forEach((f) => f({ type })); };
sandbox.__layoutNotified = null;
sandbox.__nsLayoutNotify = (on) => { sandbox.__layoutNotified = on; };
sandbox.__firstPaintAgo = -1;
sandbox.__nsFirstPaintAgo = () => sandbox.__firstPaintAgo;
sandbox.getComputedStyle = (el) => el.__style || {};

/* The engine's selection hooks, plus just enough Range/document for the
 * getSelection section to build one. */
sandbox.__selInfo = null;
sandbox.__nsSelectionInfo = () => sandbox.__selInfo;
sandbox.__stashed = null;
sandbox.__nsSetSelectionText = (t) => { sandbox.__stashed = t; };
sandbox.Range = class Range {
	constructor() {
		this.startContainer = null; this.startOffset = 0;
		this.endContainer = null; this.endOffset = 0;
		this._text = '';
	}
	setStart(n, o) { this.startContainer = n; this.startOffset = o; }
	setEnd(n, o) { this.endContainer = n; this.endOffset = o; }
	collapse(toStart) {
		if (toStart) { this.endContainer = this.startContainer; this.endOffset = this.startOffset; }
		this._text = '';
	}
	selectNodeContents(n) {
		this.startContainer = n; this.startOffset = 0;
		this.endContainer = n; this.endOffset = 1;
		this._text = n.textContent || '';
	}
	toString() { return this._text; }
};
/* A document, finally: the Selection section needs createRange(). It stays
 * as small as it can be -- several other sections branch on `global.document`
 * and would start doing DOM work if it grew. */
const docListeners = {};
sandbox.document = {
	createRange: () => new sandbox.Range(),
	addEventListener: (t, f) => { (docListeners[t] ||= []).push(f); },
	removeEventListener: () => { },
	/* A real canvas for 'canvas': the Path2D section reaches the 2D
	 * context prototype through one. */
	createElement: (tag) => String(tag).toLowerCase() === 'canvas' ?
		new sandbox.HTMLCanvasElement() :
		({ tagName: String(tag).toUpperCase() })
};

/* crypto.subtle as the BINDING provides it: digest plus the five raw
 * primitives, and nothing above them. Node's crypto stands in for mbedtls
 * here -- the point of the test is the API layer polyfill.js builds on top,
 * and the vectors it is checked against are the standard ones, so a wrong
 * primitive would fail them just the same. */
const ncrypto = require('crypto');
const nodeHash = { 'SHA-1': 'sha1', 'SHA-256': 'sha256', 'SHA-384': 'sha384',
		   'SHA-512': 'sha512' };
const u8 = (buf) => new Uint8Array(buf);
class FakeSubtle {
	digest(alg, data) {
		const name = typeof alg === 'string' ? alg : alg.name;
		return u8(ncrypto.createHash(nodeHash[name]).update(Buffer.from(data)).digest());
	}
	__hmac(hash, key, data) {
		return u8(ncrypto.createHmac(nodeHash[hash], Buffer.from(key))
			.update(Buffer.from(data)).digest());
	}
	__aesGcm(encrypt, key, iv, data, aad, tagBits) {
		const alg = 'aes-' + (key.length * 8) + '-gcm';
		const tagLen = tagBits / 8;
		if (encrypt) {
			const c = ncrypto.createCipheriv(alg, Buffer.from(key), Buffer.from(iv),
				{ authTagLength: tagLen });
			if (aad && aad.length) { c.setAAD(Buffer.from(aad)); }
			return u8(Buffer.concat([c.update(Buffer.from(data)), c.final(),
						 c.getAuthTag()]));
		}
		const body = Buffer.from(data.slice(0, data.length - tagLen));
		const tag = Buffer.from(data.slice(data.length - tagLen));
		const d = ncrypto.createDecipheriv(alg, Buffer.from(key), Buffer.from(iv),
			{ authTagLength: tagLen });
		if (aad && aad.length) { d.setAAD(Buffer.from(aad)); }
		d.setAuthTag(tag);
		try {
			return u8(Buffer.concat([d.update(body), d.final()]));
		} catch (e) {
			const err = new Error('AES-GCM authentication failed');
			err.name = 'OperationError';
			throw err;
		}
	}
	__aesCbc(encrypt, key, iv, data) {
		const alg = 'aes-' + (key.length * 8) + '-cbc';
		const c = encrypt ?
			ncrypto.createCipheriv(alg, Buffer.from(key), Buffer.from(iv)) :
			ncrypto.createDecipheriv(alg, Buffer.from(key), Buffer.from(iv));
		try {
			return u8(Buffer.concat([c.update(Buffer.from(data)), c.final()]));
		} catch (e) {
			const err = new Error('AES-CBC padding is invalid');
			err.name = 'OperationError';
			throw err;
		}
	}
	__aesCtr(key, counter, counterBits, data) {
		/* whole-block increment, as mbedtls does (see SubtleCrypto.bnd) */
		const c = ncrypto.createCipheriv('aes-' + (key.length * 8) + '-ctr',
			Buffer.from(key), Buffer.from(counter));
		return u8(Buffer.concat([c.update(Buffer.from(data)), c.final()]));
	}
	__pbkdf2(hash, pw, salt, iterations, bits) {
		return u8(ncrypto.pbkdf2Sync(Buffer.from(pw), Buffer.from(salt),
			iterations, bits / 8, nodeHash[hash]));
	}
	__hkdf(hash, key, salt, info, bits) {
		return u8(ncrypto.hkdfSync(nodeHash[hash], Buffer.from(key),
			Buffer.from(salt), Buffer.from(info), bits / 8));
	}
}
sandbox.crypto = {
	subtle: new FakeSubtle(),
	getRandomValues: (a) => { ncrypto.randomFillSync(Buffer.from(a.buffer)); return a; }
};
sandbox.Uint8Array = Uint8Array;
sandbox.ArrayBuffer = ArrayBuffer;

/* Deliberately absent, so the polyfill installs its own: */
// DOMRect, structuredClone, FileReader, EventSource

vm.createContext(sandbox);
vm.runInContext(src, sandbox, { filename: 'polyfill.js' });

let fails = 0;
function ok(name, cond, got) {
	if (cond) { console.log('  ok   ' + name); }
	else { fails++; console.log('  FAIL ' + name + '  got: ' + JSON.stringify(got)); }
}

console.log('installed:',
	['DOMRect', 'DOMRectReadOnly', 'DOMPoint', 'structuredClone', 'FileReader',
	 'EventSource', 'Blob'].map(n => n + '=' + typeof sandbox[n]).join(' '));

/* ---- DOMRect ---- */
console.log('\nDOMRect');
{
	const R = sandbox.DOMRect;
	const r = new R(10, 20, 30, 40);
	ok('x/y/width/height', r.x === 10 && r.y === 20 && r.width === 30 && r.height === 40);
	ok('derived edges', r.left === 10 && r.top === 20 && r.right === 40 && r.bottom === 60,
	   [r.left, r.top, r.right, r.bottom]);
	ok('mutating x moves left', (r.x = 5, r.left === 5 && r.right === 35), [r.left, r.right]);
	const neg = new R(10, 10, -4, -6);
	ok('negative width flips edges', neg.left === 6 && neg.right === 10 && neg.top === 4,
	   [neg.left, neg.right, neg.top]);
	ok('toJSON', JSON.stringify(new R(1, 2, 3, 4).toJSON()) ===
	   JSON.stringify({x:1,y:2,width:3,height:4,top:2,right:4,bottom:6,left:1}),
	   new R(1,2,3,4).toJSON());
	const f = R.fromRect({ x: 1, y: 2, width: 3, height: 4 });
	ok('fromRect', f instanceof R && f.width === 3);
	ok('fromRect({}) is all zero', (() => { const z = R.fromRect(); return z.x===0&&z.width===0; })());
	/* The shape the C side pushes: eight own data properties FIRST, then
	 * the prototype stamped on. The order is not incidental -- the
	 * prototype's left/top/right/bottom are getter-only, so setting them
	 * after the prototype is attached would throw (or silently no-op). */
	const cRect = {};
	for (const [k, v] of Object.entries(
		{ left: 1, top: 2, right: 5, bottom: 9, width: 4, height: 7, x: 1, y: 2 })) {
		cRect[k] = v;
	}
	Object.setPrototypeOf(cRect, R.prototype);
	ok('C-pushed rect instanceof DOMRect', cRect instanceof R);
	ok('C-pushed own props win', cRect.right === 5 && cRect.bottom === 9);
	ok('DOMRectReadOnly is the base', new R(0,0,0,0) instanceof sandbox.DOMRectReadOnly);
}

/* ---- structuredClone ---- */
console.log('\nstructuredClone');
{
	const sc = sandbox.structuredClone;
	const o = { a: 1, s: 'x', n: null, u: undefined, b: true };
	const c = sc(o);
	ok('plain object', JSON.stringify(c) === JSON.stringify(o) && c !== o);
	const cyc = { name: 'root' }; cyc.self = cyc; cyc.kids = [cyc, cyc];
	const cc = sc(cyc);
	ok('cycle survives', cc.self === cc && cc.kids[0] === cc && cc !== cyc);
	const shared = { v: 1 };
	const sh = sc({ a: shared, b: shared });
	ok('shared ref stays shared', sh.a === sh.b && sh.a !== shared);
	/* Built INSIDE the sandbox: `instanceof` is per-realm, and a host Date
	 * handed to a sandbox structuredClone is not a Date as far as that
	 * code can tell. The engine this ships to has one realm, so testing
	 * against the host's constructors would be testing the harness. */
	const inSandbox = (expr) => vm.runInContext(expr, sandbox);
	ok('Date', inSandbox(`(function () {
		var d = new Date(1700000000000), c = structuredClone(d);
		return c instanceof Date && c.getTime() === d.getTime() && c !== d;
	}())`));
	ok('RegExp', inSandbox(`(function () {
		var c = structuredClone(/ab+c/gi);
		return c instanceof RegExp && c.source === 'ab+c' &&
		       c.global && c.ignoreCase;
	}())`));
	ok('Map', inSandbox(`(function () {
		var inner = { n: 1 }, m = new Map([['k', inner]]);
		var c = structuredClone(m);
		return c instanceof Map && c.get('k').n === 1 && c.get('k') !== inner;
	}())`));
	ok('Set', inSandbox(`(function () {
		var c = structuredClone(new Set([1, 2, 3]));
		return c instanceof Set && c.has(2) && c.size === 3;
	}())`));
	ok('Uint8Array', inSandbox(`(function () {
		var a = new Uint8Array([1, 2, 3]), c = structuredClone(a);
		return c instanceof Uint8Array && c[2] === 3 && c !== a;
	}())`));
	ok('ArrayBuffer', inSandbox(`(function () {
		var b = new ArrayBuffer(4);
		new Uint8Array(b)[1] = 9;
		var c = structuredClone(b);
		return c instanceof ArrayBuffer && new Uint8Array(c)[1] === 9 && c !== b;
	}())`));
	ok('Error', inSandbox(`(function () {
		var c = structuredClone(new TypeError('boom'));
		return c instanceof Error && c.message === 'boom' && c.name === 'TypeError';
	}())`));
	const arr = [1, [2, [3]], { x: 4 }];
	ok('nested array', JSON.stringify(sc(arr)) === JSON.stringify(arr));
	let threw = null;
	try { sc(function () {}); } catch (e) { threw = e; }
	ok('function throws DataCloneError', threw && threw.name === 'DataCloneError', threw && threw.name);
	threw = null;
	try { sc({ fn: () => 1 }); } catch (e) { threw = e; }
	ok('nested function throws', threw && threw.name === 'DataCloneError', threw && threw.name);
	ok('primitives pass through', sc(5) === 5 && sc('s') === 's' && sc(null) === null && sc(undefined) === undefined);
	/* Blob is cloneable, and the clone is a Blob -- the bytes are not in an
	 * own enumerable property any more, so the generic object copy would
	 * lose them silently. */
	const blob = new sandbox.Blob(['hello']);
	ok('Blob clones', sc(blob)._blobText === 'hello');
	ok('Blob clone is a Blob', sc(blob) instanceof sandbox.Blob);
	const cf = sc(new sandbox.File(['hi'], 'a.txt', { type: 'text/plain' }));
	ok('File clone keeps name/type', cf instanceof sandbox.File &&
		cf.name === 'a.txt' && cf.type === 'text/plain' &&
		cf._blobText === 'hi');
}

/* ---- Blob/File identity ----
 *
 * A request layer decides whether a body is binary or something to
 * JSON.stringify by asking Object.prototype.toString what it has. Ours used
 * to answer "[object Object]", so compressor.io posted a picked PNG as a JSON
 * envelope with the bytes escaped inside it and got a 500 back. */
console.log('\nBlob/File identity');
{
	const B = sandbox.Blob, F = sandbox.File;
	const b = new B(['abc'], { type: 'text/plain' });
	const f = new F(['abc'], 'a.txt', { type: 'text/plain' });
	const tag = (v) => Object.prototype.toString.call(v);

	ok('Blob tag', tag(b) === '[object Blob]', tag(b));
	ok('File tag', tag(f) === '[object File]', tag(f));
	/* A browser's Blob has no own enumerable data properties, so this is
	 * "{}" -- and, crucially, stringifying one never inlines the bytes. */
	ok('JSON.stringify hides the bytes',
		JSON.stringify(b).indexOf('abc') === -1, JSON.stringify(b));
	ok('JSON.stringify hides the bytes (File)',
		JSON.stringify(f).indexOf('abc') === -1, JSON.stringify(f));
	ok('bytes still readable', b._blobText === 'abc' && b.size === 3);
}

/* ---- FileReader ---- */
console.log('\nFileReader');
const frDone = new Promise((resolve) => {
	const FR = sandbox.FileReader;
	const B = sandbox.Blob;
	const blob = new B(['héllo'], { type: 'text/plain' });
	const results = {};
	let left = 5;
	const done = () => { if (--left === 0) resolve(results); };

	ok('constants', FR.EMPTY === 0 && FR.LOADING === 1 && FR.DONE === 2);

	const r1 = new FR();
	ok('initial readyState', r1.readyState === 0);
	r1.onload = (e) => {
		results.text = r1.result;
		ok('readAsText decodes utf-8', r1.result === 'héllo', r1.result);
		ok('load event has target', e.target === r1);
		ok('readyState DONE', r1.readyState === 2);
		done();
	};
	/* the Blob polyfill stores latin-1 bytes; encode as utf-8 first */
	const utf8 = new B([Buffer.from('héllo', 'utf8').toString('latin1')], { type: 'text/plain' });
	r1.readAsText(utf8);

	const r2 = new FR();
	r2.addEventListener('load', () => {
		ok('readAsDataURL', /^data:text\/plain;base64,/.test(r2.result), r2.result);
		ok('dataURL decodes back', sandbox.atob(r2.result.split(',')[1]) === 'hello', r2.result);
		done();
	});
	r2.readAsDataURL(new B(['hello'], { type: 'text/plain' }));

	const r3 = new FR();
	r3.onload = () => {
		/* sandbox realm's ArrayBuffer, not the host's */
		const AB = vm.runInContext('ArrayBuffer', sandbox);
		const U8 = vm.runInContext('Uint8Array', sandbox);

		ok('readAsArrayBuffer', r3.result instanceof AB &&
		   new U8(r3.result)[0] === 104,
		   r3.result && new U8(r3.result)[0]);
		done();
	};
	r3.readAsArrayBuffer(new B(['hi']));

	const r4 = new FR();
	const seen = [];
	['loadstart', 'progress', 'load', 'loadend'].forEach(t =>
		r4.addEventListener(t, () => seen.push(t)));
	r4.addEventListener('loadend', () => {
		ok('event order', seen.join(',') === 'loadstart,progress,load,loadend', seen.join(','));
		done();
	});
	r4.readAsBinaryString(new B(['x']));

	const r5 = new FR();
	let aborted = false, loaded = false;
	r5.onabort = () => { aborted = true; };
	r5.onload = () => { loaded = true; };
	r5.onloadend = () => {
		ok('abort fires abort, not load', aborted && !loaded, { aborted, loaded });
		ok('abort clears result', r5.result === null);
		done();
	};
	r5.readAsText(new B(['later']));
	r5.abort();

	/* handlers set AFTER the call must still fire: the read is deferred */
	ok('read is asynchronous', r1.result === null && r1.readyState === 1,
	   [r1.result, r1.readyState]);
	void blob;
});

/* ---- EventSource ---- */
console.log('\nEventSource');
const esDone = new Promise((resolve) => {
	const ES = sandbox.EventSource;
	const es = new ES('http://example/stream');
	const got = [];
	let opened = false;

	ok('CONNECTING at construction', es.readyState === 0);
	es.onopen = () => { opened = true; };
	es.onmessage = (e) => { got.push(['message', e.data, e.lastEventId]); };
	es.addEventListener('ping', (e) => { got.push(['ping', e.data, e.lastEventId]); });

	setTimeout(() => {
		es.close();
		ok('open fired', opened);
		ok('OPEN was reached then CLOSED', es.readyState === 2, es.readyState);
		ok('first message', JSON.stringify(got[0]) === JSON.stringify(['message', 'one', '']),
		   got[0]);
		ok('multi-line data joins with \\n',
		   got[1] && got[1][1] === 'a\nb' && got[1][2] === '7', got[1]);
		ok('named event dispatches to its own listener',
		   got[2] && got[2][0] === 'ping' && got[2][1] === '{"n":1}', got[2]);
		/* The comment line is not an event: one pass over the canned body
		 * yields exactly three. The server closes at the end of the body,
		 * so the stream reconnects and replays -- a multiple of three. */
		ok('comment line is not an event', got.length % 3 === 0 && got.length >= 3,
		   got.length);
		ok('retry: parsed', es._retry === 50, es._retry);
		ok('server close triggers reconnect', StreamXHR.made.length > 1,
		   StreamXHR.made.length);
		ok('reconnect resumes with Last-Event-ID',
		   StreamXHR.made[1].headers['Last-Event-ID'] === '7',
		   StreamXHR.made[1].headers);
		ok('Accept: text/event-stream sent',
		   StreamXHR.made[0].headers.Accept === 'text/event-stream',
		   StreamXHR.made[0].headers);
		resolve();
	}, 700);
});

/* A 404 must not retry forever. Runs only after the stream test is done:
 * swapping the XHR class is global, and the first EventSource connects on a
 * timer now, so doing this up front would hand it the wrong server. */
const es404 = () => new Promise((resolve) => {
	sandbox.XMLHttpRequest = makeXHRClass(['data: nope\n\n'], 404);
	const es = new sandbox.EventSource('http://example/bad');
	let errs = 0;
	es.onerror = () => { errs++; };
	setTimeout(() => {
		ok('non-2xx closes permanently', es.readyState === 2, es.readyState);
		ok('one error, no retry storm', errs === 1, errs);
		es.close();
		resolve();
	}, 400);
});

/* ---- Path2D ---- */
console.log('\nPath2D');
{
	const P = sandbox.Path2D;
	const ctx = new sandbox.HTMLCanvasElement().getContext('2d');
	const draw = (path, method) => {
		ctx.log.length = 0;
		ctx[method || 'fill'](path);
		return ctx.log;
	};

	ok('Path2D is a constructor', typeof P === 'function');
	ok('needs new', (() => { try { P(); return false; } catch (e) { return true; } })());

	let p = new P();
	p.moveTo(1, 2);
	p.lineTo(3, 4);
	p.closePath();
	ok('records and replays', draw(p).join(' ') ===
	   'beginPath() moveTo(1,2) lineTo(3,4) closePath() fill()',
	   draw(p).join(' '));

	ok('fill rule passes through',
	   (ctx.log.length = 0, ctx.fill(p, 'evenodd'),
	    ctx.log[ctx.log.length - 1] === 'fill(evenodd)'), ctx.log);
	ok('a plain fill() is untouched',
	   (ctx.log.length = 0, ctx.fill('nonzero'), ctx.log.join(' ') === 'fill(nonzero)'),
	   ctx.log);
	ok('stroke/clip take a path too',
	   draw(p, 'stroke').indexOf('stroke()') > 0 &&
	   draw(p, 'clip').indexOf('clip()') > 0);
	ok('isPointInPath keeps its return value',
	   ctx.isPointInPath(p, 1, 2) === true);

	/* SVG path data */
	const svg = (d) => { const q = new P(d); return draw(q).join(' '); };

	ok('M/L absolute', svg('M 10 20 L 30 40') ===
	   'beginPath() moveTo(10,20) lineTo(30,40) fill()', svg('M 10 20 L 30 40'));
	ok('relative m/l', svg('m10 10 l5 5') ===
	   'beginPath() moveTo(10,10) lineTo(15,15) fill()', svg('m10 10 l5 5'));
	ok('implicit lineto after M', svg('M0 0 10 10 20 20') ===
	   'beginPath() moveTo(0,0) lineTo(10,10) lineTo(20,20) fill()',
	   svg('M0 0 10 10 20 20'));
	ok('H and V', svg('M0 0H10V20h-5v-5') ===
	   'beginPath() moveTo(0,0) lineTo(10,0) lineTo(10,20) lineTo(5,20) lineTo(5,15) fill()',
	   svg('M0 0H10V20h-5v-5'));
	ok('Z closes', svg('M0 0L10 0Z').indexOf('closePath()') > 0);
	ok('no separators, signs split numbers', svg('M0 0L10-5') ===
	   'beginPath() moveTo(0,0) lineTo(10,-5) fill()', svg('M0 0L10-5'));
	ok('exponent and bare dot', svg('M.5.5L1e1 2') ===
	   'beginPath() moveTo(0.5,0.5) lineTo(10,2) fill()', svg('M.5.5L1e1 2'));
	ok('cubic C', svg('M0 0C1 2 3 4 5 6') ===
	   'beginPath() moveTo(0,0) bezierCurveTo(1,2,3,4,5,6) fill()', svg('M0 0C1 2 3 4 5 6'));
	ok('smooth S reflects the last control point',
	   svg('M0 0C1 1 2 2 3 3S5 5 6 6') ===
	   'beginPath() moveTo(0,0) bezierCurveTo(1,1,2,2,3,3) bezierCurveTo(4,4,5,5,6,6) fill()',
	   svg('M0 0C1 1 2 2 3 3S5 5 6 6'));
	ok('quadratic Q and T', svg('M0 0Q1 1 2 0T4 0') ===
	   'beginPath() moveTo(0,0) quadraticCurveTo(1,1,2,0) quadraticCurveTo(3,-1,4,0) fill()',
	   svg('M0 0Q1 1 2 0T4 0'));
	ok('repeated coordinate sets reuse the command',
	   svg('M0 0L1 1 2 2') ===
	   'beginPath() moveTo(0,0) lineTo(1,1) lineTo(2,2) fill()', svg('M0 0L1 1 2 2'));

	/* A half-circle: the endpoint arc must land on an ellipse whose
	 * centre is the midpoint and whose radii are the ones given. */
	const half = svg('M0 0A5 5 0 0 1 10 0');
	ok('arc A becomes an ellipse', /ellipse\(5,0,5,5,0,/.test(half), half);
	ok('arc ends where it was told', /,false\) fill\(\)$/.test(half), half);
	ok('zero radius degenerates to a line',
	   svg('M0 0A0 0 0 0 1 10 0') ===
	   'beginPath() moveTo(0,0) lineTo(10,0) fill()', svg('M0 0A0 0 0 0 1 10 0'));
	ok('out-of-range radii are scaled up, not dropped',
	   /ellipse\(/.test(svg('M0 0A1 1 0 0 1 10 0')), svg('M0 0A1 1 0 0 1 10 0'));

	ok('garbage tail is dropped, not thrown on',
	   svg('M0 0L10 10 QQQ').indexOf('lineTo(10,10)') > 0,
	   svg('M0 0L10 10 QQQ'));
	ok('empty string is an empty path', svg('') === 'beginPath() fill()', svg(''));

	/* copy constructor and addPath */
	const base = new P('M0 0L1 1');
	const copy = new P(base);
	copy.lineTo(9, 9);
	ok('copy constructor deep-copies', draw(base).indexOf('lineTo(9,9)') < 0 &&
	   draw(copy).indexOf('lineTo(9,9)') > 0);

	const outer = new P();
	outer.addPath(new P('M0 0L1 1'));
	ok('addPath appends', draw(outer) .join(' ') ===
	   'beginPath() moveTo(0,0) lineTo(1,1) fill()', draw(outer).join(' '));

	const moved = new P();
	moved.addPath(new P('M0 0L1 1'), { a: 1, b: 0, c: 0, d: 1, e: 10, f: 20 });
	ok('addPath with a matrix brackets the commands in a transform',
	   draw(moved).join(' ') ===
	   'beginPath() save() transform(1,0,0,1,10,20) moveTo(0,0) lineTo(1,1) restore() fill()',
	   draw(moved).join(' '));

	const rr = new P();
	rr.roundRect(0, 0, 10, 10, 2);
	ok('roundRect draws arcs', draw(rr).filter(s => s.startsWith('arcTo')).length === 4,
	   draw(rr));
	const rr0 = new P();
	rr0.roundRect(0, 0, 10, 10, 0);
	ok('roundRect with radius 0 is a rect', draw(rr0).join(' ') ===
	   'beginPath() rect(0,0,10,10) fill()', draw(rr0).join(' '));
	const rrBig = new P();
	rrBig.roundRect(0, 0, 10, 10, 50);
	ok('roundRect clamps the radius to half the shorter side',
	   draw(rrBig).indexOf('arcTo(10,0,10,5,5)') > 0, draw(rrBig));
}

/* ---- crypto.subtle ---- */
console.log('\ncrypto.subtle');
const hex = (buf) => Buffer.from(buf instanceof ArrayBuffer ? new Uint8Array(buf) : buf)
	.toString('hex');
const bytes = (s) => new Uint8Array(Buffer.from(s, 'utf8'));
const subtleDone = (async () => {
	const s = sandbox.crypto.subtle;

	ok('digest returns a promise of an ArrayBuffer', await (async () => {
		const d = await s.digest('SHA-256', bytes('abc'));
		return d instanceof ArrayBuffer && hex(d) ===
			'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad';
	})());

	/* HMAC, RFC 4231 test case 2 */
	const hk = await s.importKey('raw', bytes('Jefe'),
		{ name: 'HMAC', hash: 'SHA-256' }, false, ['sign', 'verify']);
	ok('importKey builds a CryptoKey',
	   hk.type === 'secret' && hk.algorithm.name === 'HMAC' &&
	   hk.algorithm.hash.name === 'SHA-256' && hk.extractable === false, hk);
	const sig = await s.sign('HMAC', hk, bytes('what do ya want for nothing?'));
	ok('HMAC-SHA256 matches RFC 4231', hex(sig) ===
	   '5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843', hex(sig));
	ok('verify accepts its own signature', await s.verify('HMAC', hk, sig,
	   bytes('what do ya want for nothing?')) === true);
	ok('verify rejects a tampered signature', await (async () => {
		const bad = new Uint8Array(sig.slice(0));
		bad[0] ^= 1;
		return await s.verify('HMAC', hk, bad,
			bytes('what do ya want for nothing?')) === false;
	})());
	ok('verify rejects a changed message',
	   await s.verify('HMAC', hk, sig, bytes('other')) === false);

	/* key store: the bytes are not on the key object */
	ok('a key object carries no key material',
	   JSON.stringify(hk).indexOf('Jefe') < 0 &&
	   Object.keys(hk).every(k => ['type','extractable','algorithm','usages']
		.indexOf(k) >= 0), Object.keys(hk));
	ok('a non-extractable key cannot be exported', await (async () => {
		try { await s.exportKey('raw', hk); return false; }
		catch (e) { return e.name === 'InvalidAccessError'; }
	})());

	const ek = await s.importKey('raw', bytes('Jefe'),
		{ name: 'HMAC', hash: 'SHA-256' }, true, ['sign']);
	ok('an extractable key exports its bytes as raw',
	   hex(await s.exportKey('raw', ek)) === hex(bytes('Jefe')));
	const jwk = await s.exportKey('jwk', ek);
	ok('and as a JWK', jwk.kty === 'oct' && jwk.alg === 'HS256' &&
	   jwk.k === 'SmVmZQ', jwk);
	const back = await s.importKey('jwk', jwk, { name: 'HMAC', hash: 'SHA-256' },
		true, ['sign']);
	ok('a JWK round-trips', hex(await s.exportKey('raw', back)) ===
	   hex(bytes('Jefe')));

	/* usages are enforced */
	ok('a key may not be used outside its usages', await (async () => {
		const k = await s.importKey('raw', bytes('k'),
			{ name: 'HMAC', hash: 'SHA-256' }, false, ['verify']);
		try { await s.sign('HMAC', k, bytes('x')); return false; }
		catch (e) { return e.name === 'InvalidAccessError'; }
	})());

	/* AES-GCM round trip */
	const ak = await s.generateKey({ name: 'AES-GCM', length: 256 }, true,
		['encrypt', 'decrypt']);
	ok('generateKey makes a 256 bit AES key',
	   ak.algorithm.length === 256 &&
	   (await s.exportKey('raw', ak)).byteLength === 32);
	const iv = sandbox.crypto.getRandomValues(new Uint8Array(12));
	const ct = await s.encrypt({ name: 'AES-GCM', iv: iv }, ak, bytes('secret'));
	ok('AES-GCM ciphertext carries the tag',
	   ct.byteLength === 'secret'.length + 16, ct.byteLength);
	ok('AES-GCM decrypts back',
	   Buffer.from(new Uint8Array(await s.decrypt({ name: 'AES-GCM', iv: iv },
		ak, ct))).toString() === 'secret');
	ok('AES-GCM with additional data round-trips', await (async () => {
		const aad = bytes('header');
		const c = await s.encrypt({ name: 'AES-GCM', iv: iv, additionalData: aad },
			ak, bytes('secret'));
		const p = await s.decrypt({ name: 'AES-GCM', iv: iv, additionalData: aad },
			ak, c);
		return Buffer.from(new Uint8Array(p)).toString() === 'secret';
	})());
	ok('AES-GCM rejects a tampered ciphertext', await (async () => {
		const bad = new Uint8Array(ct.slice(0));
		bad[0] ^= 1;
		try { await s.decrypt({ name: 'AES-GCM', iv: iv }, ak, bad); return false; }
		catch (e) { return e.name === 'OperationError'; }
	})());

	/* AES-CBC round trip, including the padding */
	const ck = await s.generateKey({ name: 'AES-CBC', length: 128 }, false,
		['encrypt', 'decrypt']);
	const iv16 = sandbox.crypto.getRandomValues(new Uint8Array(16));
	const cbc = await s.encrypt({ name: 'AES-CBC', iv: iv16 }, ck,
		bytes('exactly16bytes!!'));
	ok('AES-CBC pads to the next whole block', cbc.byteLength === 32,
	   cbc.byteLength);
	ok('AES-CBC decrypts back',
	   Buffer.from(new Uint8Array(await s.decrypt({ name: 'AES-CBC', iv: iv16 },
		ck, cbc))).toString() === 'exactly16bytes!!');

	/* PBKDF2, RFC 6070 case 1 (SHA-1) */
	const pk = await s.importKey('raw', bytes('password'), 'PBKDF2', false,
		['deriveBits', 'deriveKey']);
	ok('a PBKDF2 key is never extractable', pk.extractable === false);
	const bits = await s.deriveBits({ name: 'PBKDF2', salt: bytes('salt'),
		iterations: 1, hash: 'SHA-1' }, pk, 160);
	ok('PBKDF2 matches RFC 6070',
	   hex(bits) === '0c60c80f961f0e71f3a9b524af6012062fe037a6', hex(bits));

	const dk = await s.deriveKey({ name: 'PBKDF2', salt: bytes('salt'),
		iterations: 10, hash: 'SHA-256' }, pk,
		{ name: 'AES-GCM', length: 256 }, true, ['encrypt']);
	ok('deriveKey produces a usable AES key',
	   dk.algorithm.name === 'AES-GCM' &&
	   (await s.exportKey('raw', dk)).byteLength === 32);

	/* HKDF, RFC 5869 test case 1 */
	const ik = await s.importKey('raw', new Uint8Array(22).fill(0x0b), 'HKDF',
		false, ['deriveBits']);
	const okm = await s.deriveBits({ name: 'HKDF', hash: 'SHA-256',
		salt: new Uint8Array([0,1,2,3,4,5,6,7,8,9,10,11,12]),
		info: new Uint8Array([0xf0,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9]) },
		ik, 336);
	ok('HKDF matches RFC 5869', hex(okm) ===
	   '3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf' +
	   '34007208d5b887185865', hex(okm));

	/* what is not there says so */
	ok('an unimplemented algorithm is a NotSupportedError', await (async () => {
		try {
			await s.generateKey({ name: 'RSA-OAEP', modulusLength: 2048 },
				true, ['encrypt']);
			return false;
		} catch (e) { return e.name === 'NotSupportedError'; }
	})());
	ok('an unsupported hash is a NotSupportedError', await (async () => {
		try {
			await s.importKey('raw', bytes('k'),
				{ name: 'HMAC', hash: 'MD5' }, false, ['sign']);
			return false;
		} catch (e) { return e.name === 'NotSupportedError'; }
	})());
	ok('an unsupported key format is a NotSupportedError', await (async () => {
		try {
			await s.importKey('pkcs8', bytes('k'),
				{ name: 'HMAC', hash: 'SHA-256' }, false, ['sign']);
			return false;
		} catch (e) { return e.name === 'NotSupportedError'; }
	})());
	ok('a foreign object is not a key', await (async () => {
		try { await s.sign('HMAC', { type: 'secret' }, bytes('x')); return false; }
		catch (e) { return e.name === 'InvalidAccessError'; }
	})());
	ok('failures reject, they do not throw', (() => {
		const p = s.sign('HMAC', {}, bytes('x'));
		return typeof p.then === 'function' && (p.catch(() => {}), true);
	})());
})();

/* ---- Selection ---- */
console.log('\nSelection');
{
	const sel = sandbox.getSelection();
	/* A text node in the shape the polyfill's own Range wants: it reads
	 * .data, and it is that Range document.createRange() hands back. */
	const textNode = { nodeType: 3, data: 'hello world',
			   textContent: 'hello world', childNodes: [],
			   parentNode: null, previousSibling: null,
			   nextSibling: null };

	ok('getSelection returns an object', typeof sel === 'object' && sel !== null);
	ok('document.getSelection is the same selection',
	   sandbox.document.getSelection() === sel);
	ok('getSelection is stable across calls', sandbox.getSelection() === sel);

	/* nothing selected */
	sandbox.__selInfo = null;
	ok('empty: toString', sel.toString() === '');
	ok('empty: rangeCount 0 and type None',
	   sel.rangeCount === 0 && sel.type === 'None');
	ok('empty: isCollapsed', sel.isCollapsed === true);
	ok('empty: anchorNode null', sel.anchorNode === null);
	ok('empty: getRangeAt throws',
	   (() => { try { sel.getRangeAt(0); return false; } catch (e) { return true; } })());

	/* what the user highlighted, as the engine reports it */
	sandbox.__selInfo = {
		text: 'hello', anchorNode: textNode, anchorOffset: 0,
		focusNode: textNode, focusOffset: 5
	};
	ok('user selection: toString is the selected text', sel.toString() === 'hello');
	ok('user selection: rangeCount 1, type Range',
	   sel.rangeCount === 1 && sel.type === 'Range');
	ok('user selection: not collapsed', sel.isCollapsed === false);
	ok('user selection: anchor and focus',
	   sel.anchorNode === textNode && sel.anchorOffset === 0 &&
	   sel.focusNode === textNode && sel.focusOffset === 5);

	const r = sel.getRangeAt(0);
	ok('getRangeAt builds a range over the reported ends',
	   r.startContainer === textNode && r.startOffset === 0 &&
	   r.endContainer === textNode && r.endOffset === 5);
	ok('the range is rebuilt, not cached', sel.getRangeAt(0) !== r);

	/* it tracks the engine: a live read, not a snapshot */
	sandbox.__selInfo = { text: 'world', anchorNode: textNode, anchorOffset: 6,
			      focusNode: textNode, focusOffset: 11 };
	ok('a moved selection is read again', sel.toString() === 'world');

	/* a script-made selection replaces it and is what gets copied */
	sandbox.__stashed = null;
	sel.selectAllChildren(textNode);
	ok('selectAllChildren selects the node contents',
	   sel.toString() === 'hello world' && sel.rangeCount === 1);
	ok('the selected text is stashed for execCommand("copy")',
	   sandbox.__stashed === 'hello world', sandbox.__stashed);
	ok('a script selection wins over the user one',
	   sel.anchorNode === textNode && sel.anchorOffset === 0);

	sel.removeAllRanges();
	ok('removeAllRanges clears the stash', sandbox.__stashed === '');
	ok('and hands the selection back to the engine', sel.toString() === 'world');

	const r2 = sandbox.document.createRange();
	r2.selectNodeContents(textNode);
	sel.addRange(r2);
	ok('addRange takes the range', sel.getRangeAt(0) === r2);
	ok('addRange stashes its text', sandbox.__stashed === 'hello world');
	sel.removeRange(r2);
	ok('removeRange drops it', sel.rangeCount === 1 && sel.toString() === 'world');

	sel.collapse(textNode, 3);
	ok('collapse makes a caret', sel.type === 'Caret' && sel.isCollapsed === true);
	ok('collapse(null) empties the selection',
	   (sel.collapse(null), sandbox.__selInfo = null, sel.rangeCount === 0));

	sandbox.__selInfo = null;
	ok('containsNode is false with nothing selected',
	   sel.containsNode(textNode) === false);
	sel.selectAllChildren(textNode);
	ok('containsNode finds an end of the range', sel.containsNode(textNode) === true);
	sel.removeAllRanges();
}

/* ---- ResizeObserver ---- */
console.log('\nResizeObserver');
const roDone = new Promise((resolve) => {
	const RO = sandbox.ResizeObserver;
	const el = {
		w: 100, h: 50,
		__style: { paddingLeft: '5px', paddingRight: '5px',
			   borderLeftWidth: '1px', borderRightWidth: '1px',
			   paddingTop: '0px', paddingBottom: '0px',
			   borderTopWidth: '0px', borderBottomWidth: '0px' },
		getBoundingClientRect() {
			return { width: this.w, height: this.h, left: 0, top: 0 };
		}
	};

	ok('ResizeObserver is a constructor', typeof RO === 'function');
	ok('needs a callback',
	   (() => { try { new RO(); return false; } catch (e) { return true; } })());

	let calls = [];
	const ro = new RO((entries) => { calls.push(entries); });
	ok('nothing armed before the first observe', sandbox.__layoutNotified === null);
	ro.observe(el);
	ok('observing arms the engine notification', sandbox.__layoutNotified === true);
	ok('the first observation is queued, not synchronous', calls.length === 0);

	setTimeout(() => {
		ok('initial observation delivered', calls.length === 1 &&
		   calls[0].length === 1, calls.length);
		const e = calls[0][0];
		ok('entry targets the element', e.target === el);
		ok('borderBoxSize is the border box',
		   e.borderBoxSize[0].inlineSize === 100 &&
		   e.borderBoxSize[0].blockSize === 50, e.borderBoxSize[0]);
		ok('contentRect subtracts padding and border',
		   e.contentRect.width === 88 && e.contentRect.height === 50,
		   [e.contentRect.width, e.contentRect.height]);
		ok('contentBoxSize agrees with contentRect',
		   e.contentBoxSize[0].inlineSize === 88);

		/* Reflows are coalesced into one delivery a frame (16ms) later,
		 * so every check waits past that. */
		const fire = (type, then) => {
			sandbox.__fire(type);
			setTimeout(then, 40);
		};

		/* A reflow with no size change must deliver nothing -- this is
		 * what stops a callback that writes style from looping. */
		calls = [];
		fire('__nsreflow', () => {
		ok('an unchanged size is not reported', calls.length === 0, calls.length);

		el.w = 200;
		fire('__nsreflow', () => {
		ok('a changed size is reported', calls.length === 1 &&
		   calls[0][0].borderBoxSize[0].inlineSize === 200, calls.length);

		calls = [];
		fire('resize', () => {
		ok('a window resize with no change reports nothing', calls.length === 0);

		ro.unobserve(el);
		el.w = 300;
		fire('__nsreflow', () => {
		ok('unobserve stops delivery', calls.length === 0, calls.length);

		/* observe() twice is one observation, per spec */
		const ro2 = new RO((entries) => { calls.push(entries); });
		ro2.observe(el);
		ro2.observe(el);
		setTimeout(() => {
			ok('observing twice observes once',
			   calls.length === 1 && calls[0].length === 1, calls.map(c => c.length));
			calls = [];
			ro2.disconnect();
			el.w = 400;
			fire('__nsreflow', () => {
			ok('disconnect stops delivery', calls.length === 0, calls.length);
			resolve();
			});
		}, 40);
		});
		});
		});
		});
	}, 20);
});

/* ---- performance timeline + PerformanceObserver ---- */
console.log('\nperformance');
const perfDone = new Promise((resolve) => {
	const perf = sandbox.performance;
	const PO = sandbox.PerformanceObserver;

	/* Paint timing is built lazily from the engine's first-layout age, so
	 * this has to be asked while that age is still "never". Done here, at
	 * the top and synchronously: ResizeObserver's queued first check runs
	 * on the next tick and needs a layout to have happened. */
	ok('no paint entries before the first layout',
	   perf.getEntriesByType('paint').length === 0);
	sandbox.__firstPaintAgo = 5;

	ok('performance exists', typeof perf === 'object');
	ok('PerformanceObserver is a constructor', typeof PO === 'function');
	ok('supportedEntryTypes is honest about resource timing',
	   PO.supportedEntryTypes.indexOf('mark') >= 0 &&
	   PO.supportedEntryTypes.indexOf('measure') >= 0 &&
	   PO.supportedEntryTypes.indexOf('resource') < 0,
	   PO.supportedEntryTypes);
	ok('needs a callback',
	   (() => { try { new PO(); return false; } catch (e) { return true; } })());

	const m = perf.mark('boot-start');
	ok('mark returns the entry', m.entryType === 'mark' && m.name === 'boot-start' &&
	   typeof m.startTime === 'number', m);
	ok('mark is on the timeline', perf.getEntriesByName('boot-start').length === 1);
	ok('mark honours an explicit startTime',
	   perf.mark('at-100', { startTime: 100 }).startTime === 100);
	ok('mark keeps detail', perf.mark('d', { detail: { a: 1 } }).detail.a === 1);

	perf.mark('boot-end');
	const me = perf.measure('boot', 'boot-start', 'boot-end');
	ok('measure between two marks', me.entryType === 'measure' &&
	   me.duration >= 0 && me.startTime > 0, me);
	ok('measure with options.duration',
	   perf.measure('fixed', { start: 10, duration: 5 }).duration === 5);
	ok('measure with start+end options',
	   perf.measure('se', { start: 10, end: 30 }).duration === 20);
	ok('measure with no arguments spans the whole timeline',
	   perf.measure('all').startTime === 0);
	ok('measure against an unknown mark throws SyntaxError',
	   (() => { try { perf.measure('x', 'nope'); return false; }
	            catch (e) { return e.name === 'SyntaxError'; } })());
	ok('measure resolves performance.timing attribute names',
	   perf.measure('nav', 'navigationStart').startTime === 0);

	ok('getEntriesByType filters', perf.getEntriesByType('measure')
	   .every(e => e.entryType === 'measure'));
	ok('getEntries returns a copy',
	   (() => { const a = perf.getEntries(); a.length = 0;
	            return perf.getEntries().length > 0; })());

	const before = perf.getEntriesByType('mark').length;
	perf.clearMarks('at-100');
	ok('clearMarks(name) removes just that one',
	   perf.getEntriesByType('mark').length === before - 1 &&
	   perf.getEntriesByName('at-100').length === 0);
	perf.clearMeasures();
	ok('clearMeasures() removes all measures',
	   perf.getEntriesByType('measure').length === 0);

	/* delivery */
	let seen = [];
	const obs = new PO((list, self) => {
		seen = seen.concat(list.getEntries());
		ok('callback gets the observer as its second argument', self === obs);
		ok('the list answers getEntriesByType',
		   list.getEntriesByType('mark').length === list.getEntries().length);
	});
	obs.observe({ entryTypes: ['mark'] });

	perf.mark('async-1');
	perf.mark('async-2');
	ok('delivery is queued, not synchronous', seen.length === 0, seen.length);

	setTimeout(() => {
		ok('observer received both marks in one batch',
		   seen.length === 2 && seen[0].name === 'async-1', seen.map(e => e.name));

		perf.measure('ignored', 'async-1', 'async-2');
		seen = [];

		setTimeout(() => {
			ok('a type it is not observing is not delivered', seen.length === 0,
			   seen.map(e => e.name));

			/* buffered replays what is already on the timeline */
			let got = null;
			const b = new PO((list) => { got = list.getEntries(); });
			b.observe({ type: 'mark', buffered: true });
			ok('takeRecords drains the queue before delivery',
			   b.takeRecords().length > 0 && b.takeRecords().length === 0);

			const b2 = new PO((list) => { got = list.getEntries(); });
			b2.observe({ type: 'mark', buffered: true });

			setTimeout(() => {
				ok('buffered:true replays existing entries',
				   got !== null && got.length > 0, got && got.length);

				const paint = perf.getEntriesByType('paint');
				ok('paint entries appear once a layout is reported',
				   paint.length === 2 &&
				   paint[0].name === 'first-paint' &&
				   paint[1].name === 'first-contentful-paint',
				   paint.map(e => e.name));
				ok('first paint is dated back by the reported age',
				   paint[0].startTime <= perf.now() - 5 + 1 &&
				   paint[0].startTime >= 0, paint[0].startTime);
				ok('paint entries are built once',
				   perf.getEntriesByType('paint').length === 2);
				ok('the timeline comes back in startTime order',
				   perf.getEntries().every((e, i, a) =>
				       i === 0 || a[i - 1].startTime <= e.startTime));

				obs.disconnect();
				seen = [];
				perf.mark('after-disconnect');
				setTimeout(() => {
					ok('disconnect stops delivery', seen.length === 0, seen.length);
					b2.disconnect();
					resolve();
				}, 20);
			}, 20);
		}, 20);
	}, 20);
});

Promise.all([frDone, esDone.then(es404), perfDone, roDone, subtleDone]).then(() => {
	console.log('\n' + (fails ? fails + ' FAILURES' : 'all passed'));
	process.exit(fails ? 1 : 0);
});
