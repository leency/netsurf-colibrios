/* Host-side checks for the WebAssembly binding (run by wasmtest.exe).
 * Loads tests/wasm/test1.wasm -- regenerate with tools/make_wasm_fixtures.py.
 */
var failures = 0;
function check(cond, what) {
	print((cond ? "PASS " : "FAIL ") + what);
	if (!cond) failures++;
}

check(typeof WebAssembly === "object", "WebAssembly object exists");
check(typeof WebAssembly.instantiate === "function", "instantiate exists");
check(typeof WebAssembly.Memory === "function", "Memory ctor exists");
check(WebAssembly.CompileError.prototype instanceof Error,
      "CompileError extends Error");

var bytes = readbin("../tests/wasm/test1.wasm");
check(bytes instanceof ArrayBuffer && bytes.byteLength > 0, "fixture loaded");

check(WebAssembly.validate(bytes) === true, "validate(good) is true");
check(WebAssembly.validate(new Uint8Array([1, 2, 3])) === false,
      "validate(garbage) is false");

/* Module / sync Instance */
var mod = new WebAssembly.Module(bytes);
check(mod instanceof WebAssembly.Module, "new Module works");
try {
	new WebAssembly.Module(new Uint8Array([1, 2, 3]));
	check(false, "bad Module throws");
} catch (e) {
	check(e instanceof WebAssembly.CompileError,
	      "bad Module throws CompileError");
}

var logged = [];
var imports = {
	env: {
		log: function (x) { logged.push(x); },
		mul: function (a, b) { return a * b; }
	}
};

var inst = new WebAssembly.Instance(mod, imports);
check(inst instanceof WebAssembly.Instance, "new Instance works");
var ex = inst.exports;

/* plain math */
check(ex.add(2, 3) === 5, "add(2,3) == 5");
check(ex.add(-1, 1) === 0, "add(-1,1) == 0");
check(ex.fadd(1.25, 2.5) === 3.75, "fadd(1.25,2.5) == 3.75");

/* imports round trip */
check(ex.run() === 42, "run() calls mul import -> 42");
check(logged.length === 1 && logged[0] === 42, "log import saw 42");

/* i64 -> BigInt */
check(ex.geti64() === 0x1122334455667788n, "geti64() is the right BigInt");

/* memory: data segment visible, poke/peek shared with buffer */
var mem = ex.memory;
check(mem instanceof WebAssembly.Memory, "exports.memory is a Memory");
var heap = new Uint8Array(mem.buffer);
var str = "";
for (var i = 16; heap[i] !== 0; i++) str += String.fromCharCode(heap[i]);
check(str === "wasm3 says hi", "data segment readable via buffer");

ex.poke(100, 200);
check(heap[100] === 200, "wasm store visible in JS view");
heap[101] = 77;
check(ex.peek(101) === 77, "JS write visible to wasm load");

/* grow from inside wasm detaches the old buffer */
var oldbuf = mem.buffer;
check(ex.grow(1) === 1, "grow(1) returns old page count");
check(oldbuf.byteLength === 0, "old buffer detached after wasm grow");
check(mem.buffer.byteLength === 2 * 65536, "new buffer is 2 pages");
check(new Uint8Array(mem.buffer)[100] === 200,
      "contents preserved across grow");

/* grow from JS */
check(mem.grow(1) === 2, "memory.grow(1) from JS returns old pages");
check(mem.buffer.byteLength === 3 * 65536, "3 pages after JS grow");

/* table -- exported under the module's own name, with the conventional
 * alias kept for hand-written/unminified modules */
var tab = ex.Vh;
check(tab !== undefined, "table exported under its minified name (Vh)");
check(ex.__indirect_function_table !== undefined,
      "conventional table alias also present");
check(tab.length === 1, "table length 1");
var fp = tab.get(0);
check(typeof fp === "function" && fp(20, 22) === 42,
      "table.get(0) is callable add");
check(ex.memory instanceof WebAssembly.Memory,
      "memory exported under its own name");

/* a throwing import propagates out of the wasm call */
var badinst = new WebAssembly.Instance(mod, {
	env: {
		log: function () { throw new RangeError("boom"); },
		mul: function () { return 0; }
	}
});
try {
	badinst.exports.run();
	check(false, "throwing import propagates");
} catch (e) {
	check(e instanceof RangeError && e.message === "boom",
	      "throwing import propagates the original exception");
}

/* missing import -> LinkError */
try {
	new WebAssembly.Instance(mod, { env: { log: function () {} } });
	check(false, "missing import throws");
} catch (e) {
	check(e instanceof WebAssembly.LinkError,
	      "missing import throws LinkError");
}

/* standalone Memory */
var m2 = new WebAssembly.Memory({ initial: 1, maximum: 2 });
check(m2.buffer.byteLength === 65536, "standalone Memory 1 page");
new Uint8Array(m2.buffer)[0] = 9;
check(m2.grow(1) === 1, "standalone grow");
check(new Uint8Array(m2.buffer)[0] === 9, "standalone grow keeps data");
try {
	m2.grow(1);
	check(false, "grow past maximum throws");
} catch (e) {
	check(e instanceof WebAssembly.RuntimeError, "grow past max throws");
}

/* ---- imported memory (the Emscripten shape) ------------------------- *
 * The page makes the Memory, builds its views BEFORE instantiating, and
 * the module imports it. Those pre-built views must stay live and must see
 * what the module writes -- including its data segments.
 */
var bytes2 = readbin("../tests/wasm/test2.wasm");
var immem = new WebAssembly.Memory({ initial: 1, maximum: 4 });
var HEAP = new Uint8Array(immem.buffer);   /* built before instantiation */
HEAP[5] = 123;                             /* and written to beforehand */

var inst2 = new WebAssembly.Instance(new WebAssembly.Module(bytes2),
                                     { a: { a: immem } });
var ex2 = inst2.exports;

check(immem.buffer === HEAP.buffer, "imported buffer was not replaced");
check(HEAP.buffer.byteLength === 65536, "imported buffer still 1 page");
check(ex2.pagecount() === 1, "module sees 1 page");
check(ex2.peek(5) === 123, "module reads what JS wrote before instantiation");

var s2 = "";
for (var k = 32; HEAP[k]; k++) s2 += String.fromCharCode(HEAP[k]);
check(s2 === "imported!", "data segment landed in the JS-owned buffer");

ex2.poke(7, 55);
check(HEAP[7] === 55, "pre-built view sees a wasm store");

/* A Memory that already belongs to an instance is now SHARED with the
 * next one rather than refused -- an Emscripten-style JIT instantiates
 * module after module against the main module's memory, and they are only
 * useful if they all see the same bytes. */
var inst2b = new WebAssembly.Instance(new WebAssembly.Module(bytes2),
				      { a: { a: immem } });
check(inst2b.exports.peek(7) === 55, "second instance sees the same bytes");
inst2b.exports.poke(9, 77);
check(ex2.peek(9) === 77, "a write from one instance reaches the other");
check(new Uint8Array(immem.buffer)[9] === 77, "and the JS view sees it too");

/* too-small memory is a LinkError, not a crash */
try {
	new WebAssembly.Instance(new WebAssembly.Module(bytes),
				 { env: { memory: new WebAssembly.Memory({ initial: 1 }) } });
	check(false, "wrong-shape import throws");
} catch (e) {
	check(e instanceof WebAssembly.LinkError ||
	      e instanceof WebAssembly.CompileError ||
	      e instanceof TypeError, "wrong-shape import throws cleanly");
}

/* growing an imported memory keeps the contents and reports old size */
check(immem.grow(1) === 1, "imported memory grows");
check(immem.buffer.byteLength === 131072, "imported memory is 2 pages");
check(ex2.pagecount() === 2, "module sees the grown page count");
check(new Uint8Array(immem.buffer)[7] === 55, "grow preserved contents");
/* the region moved under the sharing instance; it must re-read it */
check(inst2b.exports.pagecount() === 2, "sharing instance follows the grow");
check(inst2b.exports.peek(7) === 55, "sharing instance still sees the data");

/* ------------------------------------------------------------------ *
 * Table: JS-created, imported by a module, mutated while it runs.
 * This is the v86 shape -- see tests/wasm/test3.wasm and test4.wasm.
 * ------------------------------------------------------------------ */

var tab = new WebAssembly.Table({ element: "anyfunc", initial: 4 });
check(tab instanceof WebAssembly.Table, "new Table works");
check(tab.length === 4, "Table length is the initial size");
check(tab.get(0) === null, "an untouched slot reads null");

var bytes3 = readbin("../tests/wasm/test3.wasm");
var inst3 = new WebAssembly.Instance(new WebAssembly.Module(bytes3),
				     { env: { __indirect_function_table: tab } });
var ex3 = inst3.exports;

/* the module's element segment wrote into OUR table, not a private one */
check(typeof tab.get(1) === "function",
      "element segment landed in the imported table");
check(tab.get(1)(21) === 42, "that entry is the module's dbl()");
check(tab.get(1) === tab.get(1), "get() is identity-stable");
check(ex3.callit(1, 21) === 42, "call_indirect reaches the element entry");

/* what JS writes, running wasm sees */
tab.set(2, ex3.dbl);
check(ex3.callit(2, 5) === 10, "call_indirect reaches a JS-written entry");
check(tab.get(2) === ex3.dbl, "get() hands back what set() was given");

tab.set(2, null);
check(tab.get(2) === null, "set(i, null) clears the slot");
try {
	ex3.callit(2, 5);
	check(false, "calling a cleared slot traps");
} catch (e) {
	check(e instanceof WebAssembly.RuntimeError,
	      "calling a cleared slot is a RuntimeError");
}
try {
	ex3.callit(0, 5);
	check(false, "calling an empty slot traps");
} catch (e) {
	check(e instanceof WebAssembly.RuntimeError,
	      "calling an empty slot is a RuntimeError");
}

/* argument checking */
try {
	tab.get(99);
	check(false, "get out of range throws");
} catch (e) {
	check(e instanceof RangeError, "get out of range is a RangeError");
}
try {
	tab.set(0, function () { return 1; });
	check(false, "set of a plain JS function throws");
} catch (e) {
	check(e instanceof TypeError,
	      "set of a plain JS function is a TypeError");
}

/* grow reallocs the array the module dispatches through, so every bound
 * module has to be re-pointed at the same moment */
check(tab.grow(2) === 4, "grow returns the old length");
check(tab.length === 6, "grow extended the table");
check(ex3.callit(1, 3) === 6, "the old entries still dispatch after grow");
tab.set(5, ex3.dbl);
check(ex3.callit(5, 8) === 16, "a slot added by grow dispatches");

/* a maximum is enforced */
var capped = new WebAssembly.Table({ element: "anyfunc", initial: 1,
				     maximum: 2 });
check(capped.grow(1) === 1, "grow within maximum works");
try {
	capped.grow(1);
	check(false, "grow past maximum throws");
} catch (e) {
	check(e instanceof WebAssembly.RuntimeError,
	      "grow past maximum is a RuntimeError");
}

/* a module whose declared minimum does not fit is a LinkError */
try {
	new WebAssembly.Instance(new WebAssembly.Module(bytes3), {
		env: {
			__indirect_function_table:
				new WebAssembly.Table({ element: "anyfunc",
							initial: 2 })
		}
	});
	check(false, "too-small imported table throws");
} catch (e) {
	check(e instanceof WebAssembly.LinkError,
	      "too-small imported table is a LinkError");
}
try {
	new WebAssembly.Instance(new WebAssembly.Module(bytes3),
				 { env: { __indirect_function_table: {} } });
	check(false, "a non-Table import throws");
} catch (e) {
	check(e instanceof WebAssembly.LinkError,
	      "a non-Table import is a LinkError");
}

/* ---- the JIT shape: another instance over the same memory, its export
 * installed in the table, reached by call_indirect from the first ---- */

var bytes4 = readbin("../tests/wasm/test4.wasm");
var jit = new WebAssembly.Instance(new WebAssembly.Module(bytes4),
				   { e: { m: ex3.memory } });
ex3.poke(100, 7);
check(jit.exports.f(1) === 8, "the JIT module reads the shared memory");

tab.set(3, jit.exports.f);
check(ex3.callit(3, 1) === 8,
      "call_indirect crosses into another instance");
ex3.poke(100, 20);
check(ex3.callit(3, 2) === 22, "the cross-instance call sees later writes");

/* growing the owner's memory moves the region under the JIT instance */
ex3.memory.grow(1);
ex3.poke(100, 9);
check(jit.exports.f(0) === 9, "shared memory survives the owner growing it");
check(ex3.callit(3, 0) === 9, "indirect call still works after that grow");

/* Dropping every JS handle on the JIT instance must not free the code the
 * table still dispatches into -- the entry's wrapper is what pins it. */
tab.set(3, jit.exports.f);
jit = null;
gc();
check(ex3.callit(3, 5) === 14, "the table keeps its instance alive");

/* A second module importing the same table. Its element segment overwrites
 * slot 1 with ITS OWN dbl, so the table now points into that module's code
 * and has to keep the instance alive by itself. */
var doomed = new WebAssembly.Instance(new WebAssembly.Module(bytes3),
				      { env: { __indirect_function_table: tab } });
check(doomed.exports.callit(1, 6) === 12, "a second importer shares the table");
/* an indirect callee runs against the CALLER's linear memory, and this
 * instance has its own freshly zeroed page -- so the same slot 3 that
 * gives 14 above gives 5 here */
check(doomed.exports.callit(3, 5) === 5,
      "an indirect callee uses the caller's memory");

doomed = null;
gc();
check(tab.length === 6, "the table survives dropping an importer");
check(ex3.callit(1, 7) === 14,
      "slot 1 still dispatches into the module the table pinned");
check(tab.get(1)(4) === 8, "and get() rebuilt a live wrapper for it");

/* A table nobody imports must be collectable on its own. */
(function () {
	var t = new WebAssembly.Table({ element: "anyfunc", initial: 8 });
	t.set(0, ex3.dbl);
})();
gc();
check(true, "an orphaned table collects without a crash");

/* ---- growing the shared memory from the SHARING side ----
 * The v86 crash: a JIT module sharing the main module's memory grew it,
 * realloc moved the region, and only the grower's runtime was re-pointed.
 * The main module -- suspended below on the C stack -- kept writing through
 * the freed block until the guest allocator's freelists were garbage. */
var bytes5 = readbin("../tests/wasm/test5.wasm");
var t5 = new WebAssembly.Instance(new WebAssembly.Module(bytes5),
				  { e: { m: ex3.memory } }).exports;
check(t5.pagecount() === 2, "sharer sees the owner's current size");
ex3.poke(50, 11);
check(t5.grow(3) === 2, "grow from inside the sharing instance");
check(t5.pagecount() === 5, "sharer sees the new size");
ex3.poke(60, 22);           /* the owner writes through ITS pointer */
check(t5.peek(60) === 22, "the owner's write landed in the LIVE region");
check(t5.peek(50) === 11, "data from before the grow survived the move");
check(ex3.callit(1, 21) === 42, "owner still dispatches after the move");
check(new Uint8Array(ex3.memory.buffer)[60] === 22,
      "a fresh JS view agrees");

/* the suspended-owner variant: the owner is mid-call when the sharer
 * grows, and the owner's frame re-reads the region as the import returns */
var t5b = null;
var inst1c = new WebAssembly.Instance(mod, {
	env: {
		log: function () {},
		mul: function (a, b) { t5b.grow(2); return a * b; }
	}
});
t5b = new WebAssembly.Instance(new WebAssembly.Module(bytes5),
			       { e: { m: inst1c.exports.memory } }).exports;
check(inst1c.exports.run() === 42, "owner survives a mid-call grow");
inst1c.exports.poke(80, 33);
check(t5b.peek(80) === 33, "its later writes land in the live region");
check(t5b.pagecount() === 3, "the mid-call grow actually happened");

/* ---- re-entrancy: wasm -> JS import -> back into the SAME instance ----
 * v86's shape: its JIT modules import the main module's exports as JS
 * functions, so JIT wasm calls JS which calls main wasm -- while main wasm
 * is already executing. m3_Call always starts at runtime->stack, so if
 * suspended frames were not protected the outer chain's locals would be
 * buried. deep(n) keeps one live local per frame and returns their sum,
 * which no clobbered frame can produce. */
var bytes6 = readbin("../tests/wasm/test6.wasm");
var i6, reDepth = 0, reInner = -1, reDeep = -1;
i6 = new WebAssembly.Instance(new WebAssembly.Module(bytes6), {
	env: {
		cb: function () {
			if (reDepth++ === 0) {
				reInner = i6.exports.inner(21);
				/* deliberately deeper than the suspended chain */
				reDeep = i6.exports.deep(500);
			}
			return 0;
		}
	}
});
check(i6.exports.deep(6) === 147, "suspended frames survive re-entry");
check(reInner === 42, "the re-entrant call itself is correct");
check(reDeep === 876750, "a 500-deep re-entrant chain is correct too");

/* ---- instantiating a sharer while the owner is SUSPENDED ----
 * v86's codegen_finalize: main wasm calls a JS import, the import
 * synchronously instantiates a JIT module against main's memory, and main
 * then resumes. The attach used to stamp the shared header with the NEW
 * instance's runtime/maxStack and never restore them, so the suspended
 * owner resumed against the satellite's stack bounds -- spurious stack
 * overflows with an empty backtrace, and a later import bumped the WRONG
 * runtime's stack, so the next re-entry clobbered the suspended frames. */
var phased = null, phase = 0, phasedR2 = -1;
phased = new WebAssembly.Instance(new WebAssembly.Module(bytes6), {
	env: {
		cb: function () {
			if (phase === 1) {
				phase = 2;
				/* attach a satellite mid-import */
				new WebAssembly.Instance(
					new WebAssembly.Module(bytes5),
					{ e: { m: phased.exports.memory } });
			} else if (phase === 2) {
				phase = 3;
				/* second import of the SAME suspended chain:
				 * re-enter through it */
				phasedR2 = phased.exports.deep(30);
			}
			return 0;
		}
	}
});
phase = 1;
check(phased.exports.deep(40) === 5740,
      "suspended frames survive a mid-import attach");
check(phasedR2 === 3255, "the re-entry after the attach is correct");

/* multi-value: two results out of an export, a block that carries two
 * values through, and imports that hand back two and three of them */
var bytes7 = readbin("../tests/wasm/test7.wasm");
var mvcalls = 0;
function mv(pair, mix) {
	return new WebAssembly.Instance(new WebAssembly.Module(bytes7),
		{ env: { pair: pair, mix: mix } });
}
var mvgood = mv(function () { mvcalls++; return [3, 4]; },
		function () { return [7, 8n, 1.5]; });
var swapped = mvgood.exports.swap(1, 2);
check(Array.isArray(swapped) && swapped.length === 2 &&
      swapped[0] === 2 && swapped[1] === 1,
      "a two-result export returns [b, a]");
check(mvgood.exports.diff(10, 3) === 7,
      "a block with two params and two results passes them through");
check(mvgood.exports.sumpair() === 7,
      "an import returning [3,4] lands in both wasm slots");
check(mvcalls === 1, "and it was called exactly once");
check(mvgood.exports.takemix() === 1.5,
      "a three-result import mixes i32/i64/f64 correctly");

var mvbad = mv(function () { return 5; },
	       function () { return [0, 0n, 0]; });
try {
	mvbad.exports.sumpair();
	check(false, "a scalar from a two-result import is a TypeError");
} catch (e) {
	check(e instanceof TypeError,
	      "a scalar from a two-result import is a TypeError");
}

var mvshort = mv(function () { return [1, 2, 3]; },
		 function () { return [0, 0n, 0]; });
try {
	mvshort.exports.sumpair();
	check(false, "a wrong-length result array is a TypeError");
} catch (e) {
	check(e instanceof TypeError,
	      "a wrong-length result array is a TypeError");
}

var mvthrow = mv(function () { throw new RangeError("boom"); },
		 function () { return [0, 0n, 0]; });
try {
	mvthrow.exports.sumpair();
	check(false, "a throwing multi-value import propagates");
} catch (e) {
	check(e instanceof RangeError && e.message === "boom",
	      "a throwing multi-value import propagates");
}

/* async API */
var asyncDone = 0;
var pending = [];
pending.push(WebAssembly.compile(bytes).then(function (m) {
	check(m instanceof WebAssembly.Module, "compile() resolves a Module");
	asyncDone++;
	return WebAssembly.instantiate(m, imports);
}).then(function (i) {
	check(i instanceof WebAssembly.Instance,
	      "instantiate(Module) resolves an Instance");
	check(i.exports.add(1, 2) === 3, "async instance add works");
	asyncDone++;
}));

pending.push(WebAssembly.instantiate(bytes, imports).then(function (r) {
	check(r.module instanceof WebAssembly.Module,
	      "instantiate(bytes) has .module");
	check(r.instance.exports.add(3, 4) === 7,
	      "instantiate(bytes) has working .instance");
	asyncDone++;
}));

pending.push(WebAssembly.instantiateStreaming(
	Promise.resolve({ arrayBuffer: function () { return bytes; } }),
	imports
).then(function (r) {
	check(r.instance.exports.run() === 42, "instantiateStreaming works");
	asyncDone++;
}));

pending.push(WebAssembly.compile(new Uint8Array([9, 9, 9])).then(function () {
	check(false, "compile(garbage) rejects");
}, function (e) {
	check(e instanceof WebAssembly.CompileError,
	      "compile(garbage) rejects with CompileError");
	asyncDone++;
}));

Promise.all(pending).then(function () {
	check(asyncDone === 5, "all async paths settled (" + asyncDone + "/5)");
	print(failures === 0 ? "ALL PASS" : ("FAILURES: " + failures));
});
