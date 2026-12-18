/* PGO training workload for quickjs.c.
 *
 * Not a benchmark: a mix that walks the interpreter the way page bundles do
 * in the sweep, so gcc's branch/layout decisions favour those paths. The
 * shapes come from the 2026-09-10 profiles: React hydration (property-heavy
 * object graphs, linked fibers, closures, small arrays), styled-components
 * and Emotion (char-by-char hashing over long CSS strings, object flatten,
 * kebab-casing, a /g regex scan), plus the generic tail every bundle has
 * (JSON, Map/Set, classes, string building, exceptions, promises, Proxy for
 * our list wrappers, the parser via new Function). Keep each block a few
 * hundred ms natively; the run is the sum.
 */
"use strict";

var out = 0;                 /* sink so nothing is dead */
function sink(v) { out = (out + (typeof v === "number" ? v | 0 : 1)) | 0; }

/* ---- React-ish: fiber tree build, diff, commit ------------------------ */
function Fiber(type, key, props) {
    this.type = type; this.key = key; this.props = props;
    this.child = null; this.sibling = null; this.return = null;
    this.alternate = null; this.flags = 0; this.lanes = 0;
    this.memoizedProps = null; this.memoizedState = null;
    this.stateNode = null; this.index = 0; this.ref = null;
}
var TYPES = ["div", "span", "a", "p", "ul", "li", "section", "img", "button", "svg"];
function makeProps(i) {
    var p = { className: "c" + (i % 37), id: i & 7 ? undefined : "id" + i,
              onClick: (i & 3) ? null : function () { return i; },
              style: (i % 5) ? null : { color: "red", width: i + "px" },
              children: null, "data-i": i };
    if (i % 11 === 0) p.href = "/x/" + i;
    return p;
}
function buildTree(depth, width, counter) {
    var root = new Fiber(TYPES[counter.n % TYPES.length], null, makeProps(counter.n++));
    if (depth > 0) {
        var prev = null;
        for (var i = 0; i < width; i++) {
            var c = buildTree(depth - 1, width, counter);
            c.return = root; c.index = i; c.key = (i & 1) ? "k" + i : null;
            if (prev) prev.sibling = c; else root.child = c;
            prev = c;
        }
    }
    return root;
}
function shallowEqual(a, b) {
    if (a === b) return true;
    if (!a || !b) return false;
    var ka = Object.keys(a), kb = Object.keys(b);
    if (ka.length !== kb.length) return false;
    for (var i = 0; i < ka.length; i++) {
        var k = ka[i];
        if (!Object.prototype.hasOwnProperty.call(b, k) || a[k] !== b[k]) return false;
    }
    return true;
}
function reconcile(current, next) {
    var w = next, c = current, n = 0;
    while (w !== null) {
        w.alternate = c;
        if (c !== null && c.type === w.type && c.key === w.key) {
            w.memoizedProps = c.memoizedProps;
            if (!shallowEqual(c.props, w.props)) w.flags |= 4;
            w.lanes = c.lanes | 1;
        } else {
            w.flags |= 2;
        }
        n++;
        if (w.child !== null) { w = w.child; c = c ? c.child : null; continue; }
        while (w !== null && w.sibling === null) { w = w.return; c = c ? c.return : null; }
        if (w !== null) { w = w.sibling; c = c ? c.sibling : null; }
    }
    return n;
}
function commit(root) {
    var stack = [root], n = 0;
    while (stack.length) {
        var f = stack.pop();
        if (f.flags & 6) { f.memoizedProps = f.props; f.flags = 0; n++; }
        for (var c = f.child; c !== null; c = c.sibling) stack.push(c);
    }
    return n;
}
function reactBlock() {
    var counter = { n: 0 };
    var a = buildTree(5, 5, counter);
    for (var i = 0; i < 12; i++) {
        counter.n = i;
        var b = buildTree(5, 5, counter);
        sink(reconcile(a, b));
        sink(commit(b));
        a = b;
    }
}

/* ---- Hooks-ish: closures, small arrays, useState/useEffect shapes ---- */
function hooksBlock() {
    var hooks = [];
    function useState(init) {
        var h = { memoizedState: init, queue: [] };
        hooks.push(h);
        return [h.memoizedState, function (v) { h.queue.push(v); }];
    }
    function useMemo(fn, deps) {
        var h = { deps: deps, value: fn() };
        hooks.push(h);
        return h.value;
    }
    for (var r = 0; r < 4000; r++) {
        hooks.length = 0;
        var s = useState(r), set = s[1];
        var m = useMemo(function () { return s[0] * 2 + r; }, [s[0], r]);
        set(m); set(m + 1);
        var deps = [r, m, "x"];
        var changed = false;
        for (var i = 0; i < deps.length; i++) if (!Object.is(deps[i], deps[(i + 1) % 3])) changed = true;
        sink(changed ? hooks.length : 0);
    }
}

/* ---- styled-components / Emotion: CSS string hashing ------------------ */
var CSS_SRC = "display:flex;flex-direction:column;align-items:center;justify-content:space-between;" +
    "padding:8px 16px;margin:0 auto;color:#333;background:linear-gradient(90deg,#fff,#eee);" +
    "font-family:Helvetica,Arial,sans-serif;font-size:14px;line-height:1.5;" +
    "@media (min-width: 768px){padding:16px 32px;font-size:16px}" +
    "&:hover{color:#000;text-decoration:underline}label:Button;";
function djb2(str) {
    var h = 5381;
    for (var r = str.length; r;) h = 33 * h ^ str.charCodeAt(--r);
    return h >>> 0;
}
function murmur2(str) {
    var h = 0, k, i = 0, len = str.length;
    for (; len >= 4; ++i, len -= 4) {
        k = str.charCodeAt(i) & 0xff | (str.charCodeAt(++i) & 0xff) << 8 |
            (str.charCodeAt(++i) & 0xff) << 16 | (str.charCodeAt(++i) & 0xff) << 24;
        k = (k & 0xffff) * 0x5bd1e995 + ((k >>> 16) * 0xe995 << 16);
        k ^= k >>> 24;
        h = (k & 0xffff) * 0x5bd1e995 + ((k >>> 16) * 0xe995 << 16) ^
            (h & 0xffff) * 0x5bd1e995 + ((h >>> 16) * 0xe995 << 16);
    }
    switch (len) {
    case 3: h ^= (str.charCodeAt(i + 2) & 0xff) << 16;
    case 2: h ^= (str.charCodeAt(i + 1) & 0xff) << 8;
    case 1: h ^= str.charCodeAt(i) & 0xff;
        h = (h & 0xffff) * 0x5bd1e995 + ((h >>> 16) * 0xe995 << 16);
    }
    h ^= h >>> 13;
    h = (h & 0xffff) * 0x5bd1e995 + ((h >>> 16) * 0xe995 << 16);
    return ((h ^ h >>> 15) >>> 0).toString(36);
}
function alphaName(code) {
    var name = "";
    for (var x = Math.abs(code); x > 52; x = x / 52 | 0)
        name = String.fromCharCode(x % 52 + (x % 52 > 25 ? 39 : 97)) + name;
    return (String.fromCharCode(x % 52 + (x % 52 > 25 ? 39 : 97)) + name).replace(/(a)(d)/gi, "$1-$2");
}
function hyphenate(s) {
    var t = "";
    for (var i = 0; i < s.length; i++) {
        var ch = s[i];
        if (i === 1 && ch === "-" && s[0] === "-") return s;
        t += (ch >= "A" && ch <= "Z") ? "-" + ch.toLowerCase() : ch;
    }
    return t.startsWith("ms-") ? "-" + t : t;
}
var UNITLESS = { lineHeight: 1, zIndex: 1, opacity: 1, flex: 1, fontWeight: 1, order: 1 };
function flatten(obj) {
    var rules = [];
    for (var k in obj) {
        var v = obj[k];
        if (!obj.hasOwnProperty(k) || v == null || v === false || v === "") continue;
        if (typeof v === "object" && !Array.isArray(v)) {
            rules.push.apply(rules, [k + " {"].concat(flatten(v), ["}"]));
        } else {
            rules.push(hyphenate(k) + ": " +
                (typeof v !== "number" || v === 0 || k in UNITLESS || k.startsWith("--")
                    ? String(v).trim() : v + "px") + ";");
        }
    }
    return rules;
}
var LABEL_RE = /label:\s*([^\s;{]+)\s*(;|$)/g;
function cssBlock() {
    var styleObj = { display: "flex", flexDirection: "column", padding: 8, margin: "0 auto",
        color: "#333", lineHeight: 1.5, zIndex: 3, opacity: 0.9, "--gap": 4,
        "&:hover": { color: "#000", textDecoration: "underline", fontWeight: 700 },
        "@media (min-width: 768px)": { padding: 16, fontSize: 16, WebkitLineClamp: 2 } };
    for (var i = 0; i < 300; i++) {
        var css = CSS_SRC + "width:" + i + "px;";
        for (var j = 0; j < 6; j++) css += CSS_SRC.slice(j * 40, j * 40 + 200);
        sink(djb2(css));
        var name = murmur2(css);
        sink(alphaName(djb2(name + i)).length);
        var labels = "";
        LABEL_RE.lastIndex = 0;
        var m;
        while ((m = LABEL_RE.exec(css)) !== null) labels += "-" + m[1];
        sink(labels.length);
        var rules = flatten(styleObj);
        sink(rules.join("").length);
        var sheet = rules.join("\n").split("\n").map(function (r) { return r.trim(); }).filter(Boolean);
        sink(sheet.indexOf("}"));
    }
}

/* ---- Generic bundle tail ---------------------------------------------- */
function jsonBlock() {
    var data = [];
    for (var i = 0; i < 400; i++)
        data.push({ id: i, name: "item " + i, tags: ["a", "b", "c" + (i % 5)],
                    nested: { x: i * 1.5, y: null, z: i % 2 === 0, s: "é中" + i },
                    list: [i, i + 1, i + 2] });
    for (var r = 0; r < 8; r++) {
        var s = JSON.stringify(data);
        var back = JSON.parse(s);
        sink(back.length + s.length);
        var s2 = JSON.stringify({ a: back.slice(0, 50) }, null, 2);
        sink(JSON.parse(s2, function (k, v) { return typeof v === "number" ? v + 1 : v; }).a.length);
    }
}
function collectionsBlock() {
    var m = new Map(), st = new Set(), wm = new WeakMap();
    for (var r = 0; r < 5; r++) {
        for (var i = 0; i < 6000; i++) {
            var key = "k" + (i % 1500);
            m.set(key, (m.get(key) || 0) + i);
            st.add(i % 900);
            var o = { i: i };
            wm.set(o, i);
            sink(wm.get(o));
        }
        var total = 0;
        m.forEach(function (v) { total += v; });
        for (var v of st) total += v;
        for (var e of m.entries()) total += e[1] & 1;
        sink(total);
        sink(Array.from(m.keys()).filter(function (k) { return k.length > 3; }).length);
        m.clear(); st.clear();
    }
}
class Node2 {
    constructor(v) { this._v = v; this.children = []; }
    get value() { return this._v; }
    set value(v) { this._v = v; }
    add(c) { this.children.push(c); return this; }
    static of(v) { return new Node2(v); }
    sum() { var s = this._v; for (const c of this.children) s += c.sum(); return s; }
    *walk() { yield this; for (const c of this.children) yield* c.walk(); }
    toString() { return `Node2(${this._v})`; }
}
class Leaf extends Node2 {
    constructor(v) { super(v); this.leaf = true; }
    sum() { return super.sum() + 1; }
}
function classBlock() {
    for (var r = 0; r < 40; r++) {
        var root = Node2.of(r);
        for (var i = 0; i < 200; i++) {
            var n = (i & 1) ? new Leaf(i) : Node2.of(i);
            n.value = n.value + 1;
            root.add(n);
            if (i % 10 === 0) for (var j = 0; j < 5; j++) n.add(new Leaf(j));
        }
        sink(root.sum());
        var c = 0;
        for (const x of root.walk()) if (x instanceof Leaf) c++;
        sink(c + String(root).length);
    }
}
function stringBlock() {
    var parts = [];
    for (var r = 0; r < 60; r++) {
        var s = "";
        for (var i = 0; i < 400; i++) s += "seg" + i + (i % 7 ? "," : ";");
        var arr = s.split(",");
        sink(arr.length);
        sink(s.indexOf("seg399") + s.lastIndexOf(";") + (s.includes("seg200") ? 1 : 0));
        var up = s.toUpperCase().toLowerCase();
        sink(up.replace(/seg(\d+)/g, function (_, d) { return d | 0; }).length);
        sink(s.slice(10, 200).trim().padStart(300, "*").length);
        parts.push(s.substring(0, 50));
        sink(parts.join("|").length);
        var t = `template ${r} with ${s.length} and ${arr[3]}`;
        sink(t.length + encodeURIComponent(t).length + decodeURIComponent("%20x").length);
        sink(("" + (r * 1.5)).length + (r / 3).toFixed(2).length + parseInt("12" + r, 10) + parseFloat("1.5e" + (r % 5)));
        sink(/^seg\d+;?$/.test(arr[5]) ? 1 : 0);
        sink(s.charAt(3).charCodeAt(0) + s.codePointAt(4) + "abc".localeCompare("abd"));
        sink(Array.prototype.map.call("hello", function (ch) { return ch.charCodeAt(0); }).length);
    }
}
function arrayBlock() {
    for (var r = 0; r < 30; r++) {
        var a = [];
        for (var i = 0; i < 3000; i++) a.push((i * 7919) % 1000);
        var b = a.map(function (x) { return x * 2; }).filter(function (x) { return x & 1 ^ 1; });
        sink(b.reduce(function (p, c) { return p + c; }, 0));
        var c = a.slice().sort(function (x, y) { return x - y; });
        sink(c[0] + c[c.length - 1] + a.indexOf(500) + (a.includes(999) ? 1 : 0));
        sink(a.concat(b).length + [].concat.apply([], [a.slice(0, 10), b.slice(0, 10)]).length);
        var d = [...a.slice(0, 100), ...b.slice(0, 100)];
        var [x, y, ...rest] = d;
        sink(x + y + rest.length);
        sink(a.some(function (v) { return v > 998; }) ? a.findIndex(function (v) { return v === 3; }) : 0);
        sink(a.splice(10, 5, 1, 2, 3).length + a.shift() + (a.unshift(9) | 0) + a.reverse()[0]);
        var e = new Array(100).fill(0).map(function (_, i) { return { i: i, s: "v" + i }; });
        sink(Object.keys(e[5]).length + Object.values(e[6]).length + Object.entries(e[7]).length);
        var o = Object.assign({}, e[1], { extra: 1 }, { i: 9 });
        sink(o.i + ("extra" in o ? 1 : 0) + (delete o.extra ? 1 : 0));
        var ta = new Float64Array(256), ia = new Int32Array(256), u8 = new Uint8Array(1024);
        for (var k = 0; k < 256; k++) { ta[k] = k * 0.5; ia[k] = k << 2; u8[k * 4] = k; }
        sink(ta[100] + ia[100] + u8[400]);
    }
}
function exceptionBlock() {
    function mayThrow(i) {
        if (i % 3 === 0) throw new TypeError("bad " + i);
        if (i % 7 === 0) throw { code: i };
        return i;
    }
    var caught = 0;
    for (var i = 0; i < 20000; i++) {
        try { sink(mayThrow(i)); }
        catch (e) { caught += (e instanceof Error) ? e.message.length : e.code; }
        finally { out ^= 1; }
    }
    sink(caught);
    try { null.x; } catch (e) { sink(e.message.length); }
    try { undefinedFn(); } catch (e) { sink(e.name.length); }
    for (var j = 0; j < 500; j++) {
        var s = new Error("stack " + j).stack;
        sink(s ? s.length : 0);
    }
}
function proxyBlock() {
    /* Our generics.js list wrapper, in miniature. */
    var inner = { length: 50, item: function (i) { return this._a[i]; }, _a: [] };
    for (var i = 0; i < 50; i++) inner._a.push({ tag: "li", i: i });
    var nsItem = inner.item;
    var p = new Proxy(inner, {
        has: function (t, k) { var n = +k; return (n === n && n >= 0) ? n < t.length : k in t; },
        get: function (t, k) {
            if (typeof k === "string") { var n = +k; if (n === n && n >= 0 && n === (n | 0)) return n < t.length ? nsItem.call(t, n) : undefined; }
            return t[k];
        }
    });
    var total = 0;
    for (var r = 0; r < 4000; r++) {
        for (var j = 0; j < p.length; j++) total += p[j].i;
        if (r in p) total++;
        total += p.item(3).i;
    }
    sink(total);
    var handler = { get: function (t, k, rcv) { return Reflect.get(t, k, rcv); }, set: function (t, k, v) { t[k] = v; return true; } };
    var q = new Proxy({}, handler);
    for (var k = 0; k < 20000; k++) { q["p" + (k % 50)] = k; total += q["p" + ((k + 1) % 50)] | 0; }
    sink(total);
}
function asyncBlock() {
    var acc = 0;
    var chain = Promise.resolve(0);
    for (var i = 0; i < 3000; i++) {
        chain = chain.then(function (v) { acc += v; return v + 1; });
    }
    var all = [];
    for (var j = 0; j < 500; j++) all.push(new Promise(function (res) { res(j); }));
    Promise.all(all).then(function (vs) { acc += vs.length; });
    async function af(n) { var s = 0; for (var k = 0; k < n; k++) s += await k; return s; }
    for (var m = 0; m < 30; m++) af(50).then(function (v) { acc += v; });
    var sym = Symbol("t"), obj = {};
    obj[sym] = 1;
    obj[Symbol.iterator] = function* () { for (var i = 0; i < 100; i++) yield i; };
    var s2 = 0;
    for (var r = 0; r < 200; r++) for (var v of obj) s2 += v;
    sink(s2 + acc);
    return chain.then(function () { sink(acc); });
}
function parserBlock() {
    /* Bundles are parsed as they arrive: give the compiler its share. */
    var src = "";
    for (var i = 0; i < 300; i++) {
        src += "function f" + i + "(a,b){var c=a+b*" + i + ";if(c>10){return c-1}else{for(var k=0;k<a;k++){c+=k}}return c}\n";
        src += "var o" + i + "={x:" + i + ",y:'s" + i + "',z:[1,2,3],w:function(){return this.x}};\n";
    }
    src += "return f5(1,2)+o7.w()+f299(3,4);";
    for (var r = 0; r < 6; r++) {
        var f = new Function(src);
        sink(f());
        sink(eval("(function(){ var q = " + r + "; return [q, q*2, {a:q}]; })()")[2].a);
    }
}
function objectShapesBlock() {
    /* Polymorphic property access, the reconciler's bread and butter. */
    var objs = [];
    for (var i = 0; i < 2000; i++) {
        var o = { a: i, b: i + 1 };
        if (i & 1) o.c = i;
        if (i & 2) o.d = "d";
        if (i & 4) { o.e = null; o.f = 1.5; }
        objs.push(o);
    }
    var t = 0;
    for (var r = 0; r < 60; r++)
        for (var j = 0; j < objs.length; j++) {
            var q = objs[j];
            t += q.a + q.b + (q.c | 0) + (q.d ? 1 : 0) + (q.f || 0);
            q.a = t & 0xff;
        }
    sink(t);
    var proto = { m: function () { return this.v; } };
    var w = 0;
    for (var k = 0; k < 40000; k++) {
        var x = Object.create(proto); x.v = k;
        w += x.m();
        Object.defineProperty(x, "g", { get: function () { return this.v + 1; }, configurable: true });
        w += x.g;
    }
    sink(w);
    var d = new Date(2026, 8, 10, 12, 0, 0);
    for (var z = 0; z < 2000; z++) { d.setTime(d.getTime() + 60000); sink(d.getHours() + d.getDay()); }
    sink(Math.floor(Math.sqrt(12345)) + Math.max(1, 2, 3) + Math.round(2.5) + (Math.random() < 2 ? 1 : 0));
}

var blocks = [reactBlock, hooksBlock, cssBlock, jsonBlock, collectionsBlock, classBlock,
              stringBlock, arrayBlock, exceptionBlock, proxyBlock, parserBlock, objectShapesBlock];
var t0 = Date.now();
for (var bi = 0; bi < blocks.length; bi++) {
    var tb = Date.now();
    blocks[bi]();
    print(blocks[bi].name + " " + (Date.now() - tb) + "ms");
}
asyncBlock().then(function () { print("asyncBlock done; total " + (Date.now() - t0) + "ms out=" + out); });
