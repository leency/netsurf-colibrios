/* Inline caches for obj.name reads, writes and object-literal fields.
 *
 * Every access site remembers where the property was found and repeats
 * that by comparing shape ids. Each case below first runs a site enough
 * times to cache it, then changes something the cache must notice --
 * a prototype method replaced, a property deleted or turned into an
 * accessor, a prototype swapped, an object frozen -- and checks the next
 * access gives what a fresh lookup gives. Run through the same function
 * so the second access really hits the cached slot. */

var fail = 0;

function check(what, got, want)
{
	var ok = got === want;
	if (!ok)
		fail++;
	print((ok ? "  ok   " : "  FAIL ") + what +
	      ": got " + String(got) + (ok ? "" : ", want " + String(want)));
}

function throws(f)
{
	try {
		f();
	} catch (e) {
		return e.constructor.name;
	}
	return "none";
}

/* one read site and one write site, shared by every case */
function getX(o) { return o.x; }
function getM(o) { return o.m(); }
function setX(o, v) { o.x = v; }
function setXStrict(o, v) { "use strict"; o.x = v; }

function warm(f, o, v) {
	for (var i = 0; i < 20; i++)
		f(o, v);
}

/* ---- reads ---------------------------------------------------------- */

var o = { x: 1 };
warm(getX, o);
check("own data", getX(o), 1);
o.x = 2;
check("own data after write", getX(o), 2);

function P() {}
P.prototype.x = 10;
P.prototype.m = function () { return "proto"; };
var p = new P();
warm(getX, p);
warm(getM, p);
check("proto data", getX(p), 10);
check("proto method", getM(p), "proto");
P.prototype.m = function () { return "replaced"; };
check("proto method replaced", getM(p), "replaced");
p.x = 11;
check("own shadows proto", getX(p), 11);
delete p.x;
check("own deleted, proto again", getX(p), 10);
delete P.prototype.x;
check("proto deleted", getX(p), undefined);

/* a property appearing between receiver and holder */
function A() {}
A.prototype.x = "A";
function B() {}
B.prototype = Object.create(A.prototype);
var b = new B();
warm(getX, b);
check("depth 2", getX(b), "A");
B.prototype.x = "B";
check("shadowed in the middle", getX(b), "B");
Object.setPrototypeOf(B.prototype, { x: "other" });
delete B.prototype.x;
check("middle prototype swapped", getX(b), "other");
Object.setPrototypeOf(b, { x: "direct" });
check("receiver prototype swapped", getX(b), "direct");

/* a DOM-deep chain: found five links up, then changed at every level */
var L4 = { x: "L4" }, L3 = Object.create(L4), L2 = Object.create(L3),
    L1 = Object.create(L2), L0 = Object.create(L1), deep = Object.create(L0);
warm(getX, deep);
check("depth 6", getX(deep), "L4");
L2.x = "L2";
check("added at depth 3", getX(deep), "L2");
delete L2.x;
check("removed at depth 3", getX(deep), "L4");
Object.defineProperty(L0, "x", { get: function () { return "getter L0"; },
				 configurable: true });
check("getter added at depth 1", getX(deep), "getter L0");
delete L0.x;
Object.setPrototypeOf(L1, { x: "swapped" });
check("prototype swapped at depth 2", getX(deep), "swapped");
L4.x = "value changed";
check("unrelated holder value", getX(Object.create(L4)), "value changed");

/* a prototype that is also read as a receiver */
function Q() {}
Q.prototype.x = "q";
var q = new Q();
warm(getX, q);
warm(getX, Q.prototype);
Q.prototype.x = "q2";
check("prototype as receiver", getX(Q.prototype), "q2");
check("instance after write to prototype", getX(q), "q2");

/* data turned into an accessor and back */
var acc = { x: 1 };
warm(getX, acc);
Object.defineProperty(acc, "x", { get: function () { return "getter"; },
				  configurable: true });
check("data -> getter", getX(acc), "getter");
Object.defineProperty(acc, "x", { value: "data", configurable: true });
check("getter -> data", getX(acc), "data");

/* getters on the prototype see the receiver */
function G(v) { this.v = v; }
Object.defineProperty(G.prototype, "x", { get: function () { return this.v; },
					  configurable: true });
var g1 = new G(1), g2 = new G(2);
warm(getX, g1);
check("proto getter this (1)", getX(g1), 1);
check("proto getter this (2)", getX(g2), 2);
Object.defineProperty(G.prototype, "x", { get: undefined });
check("getter removed", getX(g1), undefined);

/* absent everywhere, then added to Object.prototype */
var bare = {};
warm(getX, bare);
check("absent", getX(bare), undefined);
Object.prototype.x = "objproto";
check("added to Object.prototype", getX(bare), "objproto");
delete Object.prototype.x;
check("removed again", getX(bare), undefined);

var nul = Object.create(null);
warm(getX, nul);
check("null prototype, absent", getX(nul), undefined);
nul.x = 5;
check("null prototype, added", getX(nul), 5);

/* same layout, different class: a Proxy must not take an object's entry */
var plain = Object.create(null);
var px = new Proxy(Object.create(null), { get: function () { return "trap"; } });
warm(getX, plain);
check("plain, null prototype", getX(plain), undefined);
check("proxy after plain", getX(px), "trap");

/* arrays: named properties are ordinary, indexes are not */
var arr = [1, 2, 3];
warm(getX, arr);
check("array, absent name", getX(arr), undefined);
Array.prototype.x = "arrproto";
check("array, name on Array.prototype", getX(arr), "arrproto");
delete Array.prototype.x;
function getPush(a) { return a.push; }
warm(getPush, arr);
check("array method", getPush([]) === Array.prototype.push, true);

/* primitives read through their prototype */
function getUp(s) { return s.toUpperCase(); }
warm(getUp, "a");
check("string method", getUp("abc"), "ABC");
String.prototype.toUpperCase = function () { return "patched"; };
check("string method patched", getUp("abc"), "patched");
function getLen(s) { return s.length; }
warm(getLen, "ab");
check("string length", getLen("abcd"), 4);
function getFixed(n) { return n.toFixed(1); }
warm(getFixed, 1);
check("number method", getFixed(2.25), "2.3");
check("same site, string then number", getX("s"), undefined);
Number.prototype.x = "numx";
check("number read after string", getX(3), "numx");
check("string still undefined", getX("s"), undefined);
delete Number.prototype.x;

/* typed arrays answer numeric-looking names themselves */
var ta = new Uint8Array(4);
function getInf(t) { return t.Infinity; }
warm(getInf, ta);
check("typed array canonical numeric name", getInf(ta), undefined);

/* ---- writes --------------------------------------------------------- */

var w = { x: 0 };
warm(setX, w, 1);
setX(w, 5);
check("own write", w.x, 5);
Object.freeze(w);
setX(w, 6);
check("frozen, sloppy write ignored", w.x, 5);
check("frozen, strict write throws", throws(function () { setXStrict(w, 7); }),
      "TypeError");

function S() { this.log = []; }
Object.defineProperty(S.prototype, "x", {
	set: function (v) { this.log.push(v); }, configurable: true });
var s = new S();
warm(setX, s, 1);
setX(s, 42);
check("proto setter", s.log[s.log.length - 1], 42);
check("proto setter made no own property", s.hasOwnProperty("x"), false);
Object.defineProperty(S.prototype, "x", { value: 0, writable: false,
					  configurable: true });
setX(s, 43);
check("proto now read-only: no add", s.hasOwnProperty("x"), false);
check("proto now read-only: strict throws",
      throws(function () { setXStrict(s, 44); }), "TypeError");

/* adding: the constructor pattern */
function Pt(a, b) { this.a = a; this.b = b; }
var pts = [];
for (var i = 0; i < 50; i++)
	pts.push(new Pt(i, -i));
check("constructed objects", pts[49].a + "," + pts[49].b, "49,-49");
check("constructed key order", Object.keys(pts[3]).join(), "a,b");
Pt.prototype.b = 0;
Object.defineProperty(Pt.prototype, "a", { set: function (v) { this._a = v; },
					   configurable: true });
var pt = new Pt(7, 8);
check("setter appeared on prototype: no own a", pt.hasOwnProperty("a"), false);
check("setter appeared on prototype: setter ran", pt._a, 7);
check("inherited writable b shadowed", pt.hasOwnProperty("b") && pt.b, 8);

var ne = {};
warm(setX, {}, 1);
Object.preventExtensions(ne);
setX(ne, 1);
check("non-extensible: no add", ne.hasOwnProperty("x"), false);
check("non-extensible: strict throws",
      throws(function () { setXStrict(ne, 1); }), "TypeError");

/* polymorphic and megamorphic sites stay correct */
var shapes = [];
for (i = 0; i < 100; i++) {
	var obj = {};
	obj["k" + i] = i;
	obj.x = i;
	shapes.push(obj);
}
var sum = 0;
for (var r = 0; r < 3; r++)
	for (i = 0; i < 100; i++)
		sum += getX(shapes[i]);
check("megamorphic reads", sum, 3 * 4950);
for (i = 0; i < 100; i++)
	setX(shapes[i], 1);
sum = 0;
for (i = 0; i < 100; i++)
	sum += getX(shapes[i]);
check("megamorphic writes", sum, 100);

/* a megamorphic site reads and writes plain data inline; everything else
   must still take the generic path */
function megaGet(o) { return o.y; }
function megaArg(o) { var t = o; return t.y; }
function megaCall(o) { return o.m(); }
function megaSet(o, v) { "use strict"; o.y = v; }
for (r = 0; r < 2; r++)
	for (i = 0; i < 100; i++) {
		shapes[i].y = i;
		shapes[i].m = function () { return 1; };
		megaGet(shapes[i]); megaArg(shapes[i]); megaCall(shapes[i]);
		megaSet(shapes[i], i);
	}
var mp = { y: "proto", m: function () { return "pm"; } };
check("mega: proto data", megaGet(Object.create(mp)), "proto");
check("mega: proto data, local", megaArg(Object.create(mp)), "proto");
check("mega: proto method", megaCall(Object.create(mp)), "pm");
check("mega: absent", megaGet({ q: 1 }), undefined);
check("mega: null proto", megaGet(Object.create(null)), undefined);
var mg = 0;
check("mega: own getter", megaGet({ get y() { mg++; return "g"; } }), "g");
check("mega: proto getter", megaGet(Object.create({ get y() { mg++; return "pg"; } })), "pg");
check("mega: getters ran", mg, 2);
var marr = [1, 2]; marr.y = "arr";
check("mega: array", megaGet(marr), "arr");
check("mega: string", megaGet(new String("s")), undefined);
String.prototype.y = "sp";
check("mega: string primitive", megaGet("s"), "sp");
delete String.prototype.y;
check("mega: proxy", megaGet(new Proxy({}, { get: function () { return "px"; } })), "px");
var mo = { y: 1 };
megaSet(mo, 2);
check("mega: own write", mo.y, 2);
var mro = Object.defineProperty({}, "y", { value: 1, writable: false });
var mthrew = false;
try { megaSet(mro, 2); } catch (e) { mthrew = e instanceof TypeError; }
check("mega: read-only write throws", mthrew && mro.y === 1, true);
var mfz = Object.freeze({ y: 1 });
mthrew = false;
try { megaSet(mfz, 2); } catch (e) { mthrew = e instanceof TypeError; }
check("mega: frozen write throws", mthrew && mfz.y === 1, true);
var msv;
megaSet({ set y(v) { msv = v; } }, 7);
check("mega: own setter", msv, 7);
megaSet(Object.create({ set y(v) { msv = v * 2; } }), 7);
check("mega: proto setter", msv, 14);
var madd = { q: 1 };
megaSet(madd, 3);
check("mega: add", madd.y, 3);
var mlen = [1, 2, 3];
Object.defineProperty(mlen, "y", { value: 0, writable: true });
megaSet(mlen, 5);
check("mega: array own write", mlen.y + mlen.length, 8);
/* a define site that sees many shapes: the spread's result */
function megaDef(src) { return { ...src, z: 1 }; }
for (i = 0; i < 100; i++)
	megaDef(shapes[i]);
check("mega: define", JSON.stringify(megaDef({ a: 1 })), '{"a":1,"z":1}');
Object.defineProperty(Object.prototype, "z", {
	set: function () { throw new Error("setter must not run"); },
	configurable: true });
check("mega: define ignores prototype setter", megaDef({ b: 2 }).z, 1);
delete Object.prototype.z;
check("mega: define over a read-only own",
      JSON.stringify(megaDef(Object.defineProperty({}, "z", { value: 5, enumerable: true }))),
      '{"z":1}');

/* ---- object literals (define_field) --------------------------------- */

function lit(v) { return { a: v, b: v + 1 }; }
for (i = 0; i < 20; i++)
	lit(i);
check("literal", JSON.stringify(lit(1)), '{"a":1,"b":2}');
Object.defineProperty(Object.prototype, "b", {
	set: function () { throw new Error("setter must not run"); },
	configurable: true });
check("literal ignores prototype setter", JSON.stringify(lit(2)),
      '{"a":2,"b":3}');
delete Object.prototype.b;
function dup(v) { return { a: v, a: v * 2 }; }
for (i = 0; i < 20; i++)
	dup(i);
check("duplicate literal keys", JSON.stringify(dup(3)), '{"a":6}');

class F { a = 1; b = this.a + 1; }
for (i = 0; i < 20; i++)
	new F();
check("class fields", JSON.stringify(new F()), '{"a":1,"b":2}');

/* a cached shape must not keep its objects alive: everything here is
   garbage now, and the leak check is the runtime's own at exit */
pts = shapes = null;

print(fail ? fail + " inline cache test(s) FAILED" : "inline cache: all passed");
