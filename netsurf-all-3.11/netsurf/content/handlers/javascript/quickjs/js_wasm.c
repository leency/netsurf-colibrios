/*
 * WebAssembly JS API over wasm3, for the QuickJS engine build.
 *
 * MVP scope, deliberately:
 *  - WebAssembly.{validate,compile,instantiate}, Module, Instance,
 *    Memory (buffer + grow), plus CompileError/LinkError/RuntimeError.
 *  - Function imports and exports with i32/i64/f32/f64 (i64 <-> BigInt).
 *  - memory.buffer is the REAL wasm3 linear memory exposed as an external
 *    ArrayBuffer; it is detached and re-created whenever wasm3 moves or
 *    grows the region, which is exactly the contract Emscripten's
 *    updateMemoryViews() relies on.
 *  - IMPORTED memory, which is what Emscripten emits by default: the page
 *    creates the Memory, the module imports it, and the region the page is
 *    already viewing becomes the module's linear memory (see struct
 *    nsw_memory for why it has to be that direction).
 *  - Table, for real: JS can construct one, and a module may import it.
 *    The Table OWNS the IM3Function array that bound modules use as their
 *    table0, so wasm3's call_indirect dispatches through exactly what JS
 *    wrote -- which is what a wasm JIT needs (v86 compiles a module per
 *    basic block and installs its export with table.set).
 *  - Global: JS-side value box only; imported/exported wasm globals are not
 *    wired (wasm3 has no public API for setting imported globals).
 *  - Multi-value, which wasm3 has always supported: multi-result exports
 *    come back as an Array, and an import declared with several results
 *    hands back an array of them.
 *
 * Not here: threads, SIMD, exceptions, multiple memories (wasm3 0.5
 * itself lacks these).
 *
 * Ownership: every Instance owns a private m3 Runtime, but they all share
 * ONE m3 Environment -- func types are interned there, and call_indirect
 * type-checks by comparing IM3FuncType pointers, so a function reached
 * through a table from another instance only passes that check if both
 * were parsed in the same environment.  A Module is just a validated copy
 * of the bytes -- wasm3 parses a module afresh per instantiation because
 * m3_LoadModule transfers ownership into the runtime.
 *
 * Instances do not share linear memory by default, but they can on
 * purpose: importing a WebAssembly.Memory that is already another
 * instance's memory points this runtime at the same region without taking
 * ownership of it (Emscripten-style JIT modules all import the main
 * module's memory).
 *
 * Lifetime wiring is done with ordinary (hidden) JS properties rather than
 * opaque-side JSValues wherever possible, so the cycle collector can see
 * the graph: exports functions carry the instance in their func_data,
 * Memory/Table objects carry it in a hidden property, and the exported
 * ArrayBuffer carries it too (a HEAP8 view outliving the instance must not
 * read freed memory).
 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "quickjs.h"

#include "wasm3.h"
#include "m3_env.h"

#include "js_wasm.h"

#define NSW_PAGE_SIZE 65536u
/* wasm3 interpreter stack, in bytes.  Emscripten programs keep their own
 * data stack inside linear memory, so this only needs to cover interpreter
 * call depth. */
#define NSW_M3_STACK (128 * 1024)
/* Matches wasm3's own d_m3MaxSaneTableSize, which bounds what an element
 * segment may write, so a JS-side table can never be too small for one. */
#define NSW_MAX_TABLE 100000u

static JSClassID nsw_module_class_id;
static JSClassID nsw_instance_class_id;
static JSClassID nsw_memory_class_id;
static JSClassID nsw_table_class_id;
static JSClassID nsw_global_class_id;

/* Marker M3Result for "the JS import threw"; the JS exception itself is
 * parked in the instance and rethrown once m3_Call unwinds. */
static const char nsw_err_js_exception[] = "JS import raised an exception";

struct nsw_module {
	uint8_t *bytes;
	size_t len;
};

struct nsw_tramp {
	struct nsw_instance *inst;
	JSValue fn;		/* dup'd; freed/marked via the instance */
};

struct nsw_instance {
	IM3Environment env;
	IM3Runtime rt;
	IM3Module mod;
	int loaded;		/* mod ownership passed to rt */
	uint8_t *wasm_copy;	/* backing bytes the module points into */

	JSContext *ctx;		/* context imports are called in */

	struct nsw_tramp **tramps;
	size_t ntramps;

	JSValue pending_exc;	/* exception from a JS import, if any */
	int has_pending;

	/* cached ArrayBuffer over the linear memory */
	JSValue membuf;
	uint8_t *membuf_ptr;
	uint32_t membuf_len;

	/* Table whose array is this module's table0, if any. Unbound in the
	 * finalizer, BEFORE m3_FreeRuntime frees the module. */
	struct nsw_table *table;

	/* Set when the imported memory belongs to another instance: that
	 * instance owns the region, we only point at it. Held as the JS
	 * object so the owner cannot be collected while we run. */
	JSValue memowner_obj;
	int mem_shared;
};

/*
 * A Memory object owns a region laid out the way wasm3 wants its linear
 * memory: an M3MemoryHeader followed by the pages themselves. That is what
 * lets an IMPORTED memory work without copying.
 *
 * The direction matters. Emscripten builds its HEAP8/HEAPU32 views right
 * after `new WebAssembly.Memory(...)` and *before* instantiation, and it
 * only rebuilds them when it grows memory -- so the bytes the page is
 * already looking at have to become the module's memory, not the other way
 * round. Binding therefore hands this region to the runtime
 * (`rt->memory.mallocated = hdr`) and the page's ArrayBuffer stays valid
 * and un-detached.
 *
 * `owns_region` flips off at that moment: from then on m3_FreeRuntime
 * frees it (wasm3's allocator is plain calloc/realloc/free, so the region
 * can cross that boundary safely).
 */
struct nsw_memory {
	struct nsw_instance *inst;	/* set once bound to a runtime */

	M3MemoryHeader *hdr;		/* region start; data is hdr + 1 */
	int owns_region;
	uint32_t pages;
	uint32_t max_pages;		/* 0 = unlimited */
	JSValue buf;			/* ArrayBuffer over the pages */
};

static uint8_t *nsw_mem_data(struct nsw_memory *mem)
{
	return mem->hdr != NULL ? (uint8_t *)(mem->hdr + 1) : NULL;
}

/*
 * One M3Environment for the whole process.
 *
 * wasm3 interns func types per environment, and call_indirect type-checks
 * by comparing IM3FuncType POINTERS (d_m3Op(CallIndirect) in m3_exec.h).
 * A function reached through a table but compiled in another instance
 * therefore only passes that check when both were parsed here.  It is
 * never freed: an environment holds interned types and a recycled pool of
 * code pages, so it behaves as a high-water-mark cache rather than a leak,
 * and freeing it would invalidate types that live modules still point at.
 */
static IM3Environment nsw_shared_env(void)
{
	static IM3Environment env;

	if (env == NULL)
		env = m3_NewEnvironment();
	return env;
}

/* m3_GetMemory() dereferences memory.mallocated without checking it, and a
 * module that declares no memory at all leaves it NULL. */
static uint8_t *nsw_runtime_mem(IM3Runtime rt, uint32_t *osize)
{
	if (rt == NULL || rt->memory.mallocated == NULL) {
		if (osize != NULL)
			*osize = 0;
		return NULL;
	}
	return m3_GetMemory(rt, osize, 0);
}

/*
 * A Table owns the IM3Function array that bound modules use as their
 * table0, so wasm3's call_indirect (d_m3Op(CallIndirect) in m3_exec.h)
 * dispatches straight through what JS has written -- no interpreter change
 * and no copy that could drift.
 *
 * The array can outlive the JS Table object: a module still points at it
 * until its instance is collected. Hence the refcount -- one for the JS
 * object, one per bound module. grow() reallocs, so every bound module is
 * re-pointed in the same breath, and m3_FreeModule leaves the array alone
 * because the module is flagged table0Foreign.
 *
 * bound[].inst_obj is BORROWED, not dup'd: a binding only exists inside a
 * live instance, and that instance holds the Table object, so there is
 * nothing to keep alive here and one fewer reference cycle to collect.
 */
struct nsw_bound {
	IM3Module mod;
	JSValueConst inst_obj;	/* borrowed; the instance outlives the bind */
};

struct nsw_table {
	int refs;		/* JS object + one per bound module */

	IM3Function *funcs;	/* the array bound modules use as table0 */
	JSValue *jsrefs;	/* what get() hands back, and what pins the
				 * instance owning each entry */
	uint32_t size;
	uint32_t max;		/* 0 = unlimited */

	struct nsw_bound *bound;
	uint32_t nbound;

	/* Instances whose element segments wrote into this table. Those
	 * slots point straight at that module's code, so the table has to
	 * keep it alive -- held for the table's lifetime rather than per
	 * slot, which would cost a JS object per entry on a big Emscripten
	 * table. */
	JSValue *writers;
	uint32_t nwriters;
};

struct nsw_global {
	JSValue value;
	int mutable_;
};

/* ------------------------------------------------------------------ */
/* helpers                                                            */
/* ------------------------------------------------------------------ */

static JSValue nsw_throw_named(JSContext *ctx, const char *cls,
			       const char *msg)
{
	JSValue global, wa, ctor, err;
	JSValue arg;

	/* HUNTING google maps: every wasm failure funnels through here, and
	 * the page swallows all of them. Name each one. */
	{
		extern void nsk_log(const char *);
		char b[220];

		snprintf(b, sizeof(b), "WASMERR %.20s: %.160s\n",
			 cls ? cls : "?", msg ? msg : "");
		nsk_log(b);
	}

	global = JS_GetGlobalObject(ctx);
	wa = JS_GetPropertyStr(ctx, global, "WebAssembly");
	JS_FreeValue(ctx, global);
	ctor = JS_GetPropertyStr(ctx, wa, cls);
	JS_FreeValue(ctx, wa);

	if (JS_IsFunction(ctx, ctor)) {
		arg = JS_NewString(ctx, msg);
		err = JS_CallConstructor(ctx, ctor, 1, &arg);
		JS_FreeValue(ctx, arg);
		JS_FreeValue(ctx, ctor);
		if (!JS_IsException(err))
			return JS_Throw(ctx, err);
		return err;
	}
	JS_FreeValue(ctx, ctor);
	return JS_ThrowTypeError(ctx, "%s: %s", cls, msg);
}

/* BufferSource -> pointer/len.  Returns NULL with a pending exception on
 * a non-buffer argument. */
static uint8_t *nsw_get_bytes(JSContext *ctx, JSValueConst v, size_t *plen)
{
	uint8_t *ptr;
	size_t len, offset, bpe;
	JSValue ab;

	ptr = JS_GetArrayBuffer(ctx, &len, v);
	if (ptr != NULL) {
		*plen = len;
		return ptr;
	}
	JS_FreeValue(ctx, JS_GetException(ctx));

	ab = JS_GetTypedArrayBuffer(ctx, v, &offset, &len, &bpe);
	if (JS_IsException(ab)) {
		/* QuickJS says "not a TypedArray", which points at the
		 * engine rather than at the caller. The usual cause is a
		 * Response reaching here because arrayBuffer() was missing
		 * or not awaited, so name what was actually expected. */
		JS_FreeValue(ctx, JS_GetException(ctx));
		JS_ThrowTypeError(ctx, "expected a BufferSource "
				  "(ArrayBuffer or typed array) of wasm bytes");
		return NULL;
	}
	ptr = JS_GetArrayBuffer(ctx, &bpe, ab);
	JS_FreeValue(ctx, ab);
	if (ptr == NULL)
		return NULL;
	*plen = len;
	return ptr + offset;
}

/* One wasm value -> JS.  slot is the 8-byte stack slot. */
static JSValue nsw_wasm_to_js(JSContext *ctx, uint8_t type,
			      const uint64_t *slot)
{
	switch (type) {
	case c_m3Type_i32:
		return JS_NewInt32(ctx, *(const int32_t *)slot);
	case c_m3Type_i64:
		return JS_NewBigInt64(ctx, *(const int64_t *)slot);
	case c_m3Type_f32:
		return JS_NewFloat64(ctx, *(const float *)slot);
	case c_m3Type_f64:
		return JS_NewFloat64(ctx, *(const double *)slot);
	default:
		return JS_UNDEFINED;
	}
}

/* JS -> one wasm value.  Returns -1 with pending exception. */
static int nsw_js_to_wasm(JSContext *ctx, uint8_t type, JSValueConst v,
			  uint64_t *slot)
{
	*slot = 0;
	switch (type) {
	case c_m3Type_i32: {
		int32_t i;
		if (JS_ToInt32(ctx, &i, v))
			return -1;
		*(int32_t *)slot = i;
		return 0;
	}
	case c_m3Type_i64: {
		int64_t i;
		if (JS_IsBigInt(v)) {
			if (JS_ToBigInt64(ctx, &i, v))
				return -1;
		} else {
			if (JS_ToInt64(ctx, &i, v))
				return -1;
		}
		*(int64_t *)slot = i;
		return 0;
	}
	case c_m3Type_f32: {
		double d;
		if (JS_ToFloat64(ctx, &d, v))
			return -1;
		*(float *)slot = (float)d;
		return 0;
	}
	case c_m3Type_f64: {
		double d;
		if (JS_ToFloat64(ctx, &d, v))
			return -1;
		*(double *)slot = d;
		return 0;
	}
	default:
		JS_ThrowTypeError(ctx, "unsupported wasm value type %d", type);
		return -1;
	}
}

/* ------------------------------------------------------------------ */
/* Memory                                                             */
/* ------------------------------------------------------------------ */

static void nsw_memory_finalizer(JSRuntime *rt, JSValueConst val)
{
	struct nsw_memory *mem = JS_GetOpaque(val, nsw_memory_class_id);

	if (mem == NULL)
		return;
	if (mem->owns_region)
		free(mem->hdr);		/* otherwise the runtime owns it */
	JS_FreeValueRT(rt, mem->buf);
	free(mem);
}

static void nsw_memory_mark(JSRuntime *rt, JSValueConst val,
			    JS_MarkFunc *mark_func)
{
	struct nsw_memory *mem = JS_GetOpaque(val, nsw_memory_class_id);

	if (mem != NULL)
		JS_MarkValue(rt, mem->buf, mark_func);
}

static JSClassDef nsw_memory_class = {
	"Memory",
	.finalizer = nsw_memory_finalizer,
	.gc_mark = nsw_memory_mark,
};

/* Refresh the cached ArrayBuffer over an instance's linear memory.  Called
 * from the buffer getter and after anything that may have grown/moved it. */
static JSValue nsw_instance_membuf(JSContext *ctx, JSValueConst inst_obj,
				   struct nsw_instance *inst)
{
	uint32_t size = 0;
	uint8_t *ptr = nsw_runtime_mem(inst->rt, &size);

	if (ptr == NULL) {
		ptr = (uint8_t *)"";
		size = 0;
	}

	if (!JS_IsUndefined(inst->membuf) &&
	    inst->membuf_ptr == ptr && inst->membuf_len == size)
		return JS_DupValue(ctx, inst->membuf);

	if (!JS_IsUndefined(inst->membuf)) {
		JS_DetachArrayBuffer(ctx, inst->membuf);
		JS_FreeValue(ctx, inst->membuf);
		inst->membuf = JS_UNDEFINED;
	}

	inst->membuf = JS_NewArrayBuffer(ctx, ptr, size, 0, NULL, NULL, false);
	if (JS_IsException(inst->membuf)) {
		inst->membuf = JS_UNDEFINED;
		return JS_EXCEPTION;
	}
	/* Keep the instance (and so the m3 runtime backing this pointer)
	 * alive for as long as any view of the buffer is. */
	JS_DefinePropertyValueStr(ctx, inst->membuf, "__nsk_wasm_owner",
				  JS_DupValue(ctx, inst_obj), 0);
	inst->membuf_ptr = ptr;
	inst->membuf_len = size;
	return JS_DupValue(ctx, inst->membuf);
}

static JSValue nsw_memory_get_buffer(JSContext *ctx, JSValueConst this_val)
{
	struct nsw_memory *mem = JS_GetOpaque2(ctx, this_val,
					       nsw_memory_class_id);

	if (mem == NULL)
		return JS_EXCEPTION;

	if (mem->inst != NULL) {
		JSValue inst_obj = JS_GetPropertyStr(ctx, this_val,
						     "__nsk_wasm_instance");
		JSValue buf = nsw_instance_membuf(ctx, inst_obj, mem->inst);
		JS_FreeValue(ctx, inst_obj);
		return buf;
	}

	if (JS_IsUndefined(mem->buf)) {
		mem->buf = JS_NewArrayBuffer(ctx, nsw_mem_data(mem),
					     (size_t)mem->pages * NSW_PAGE_SIZE,
					     0, NULL, NULL, false);
		if (JS_IsException(mem->buf)) {
			mem->buf = JS_UNDEFINED;
			return JS_EXCEPTION;
		}
	}
	return JS_DupValue(ctx, mem->buf);
}

static JSValue nsw_memory_grow(JSContext *ctx, JSValueConst this_val,
			       int argc, JSValueConst *argv)
{
	struct nsw_memory *mem = JS_GetOpaque2(ctx, this_val,
					       nsw_memory_class_id);
	uint32_t delta = 0;
	uint32_t old_pages;

	if (mem == NULL)
		return JS_EXCEPTION;
	if (argc > 0 && JS_ToUint32(ctx, &delta, argv[0]))
		return JS_EXCEPTION;

	if (mem->inst != NULL) {
		struct nsw_instance *inst = mem->inst;
		M3Result res;

		old_pages = (inst->rt->memory.mallocated ? m3_GetMemorySize(inst->rt) : 0) / NSW_PAGE_SIZE;
		res = ResizeMemory(inst->rt, old_pages + delta);
		{
			extern void nsk_log(const char *);
			char b[140];

			snprintf(b, sizeof(b),
				 "WASMMEM js-grow %u +%u -> %s\n",
				 (unsigned)old_pages, (unsigned)delta,
				 res != NULL ? res : "ok");
			nsk_log(b);
		}
		if (res != NULL)
			return nsw_throw_named(ctx, "RuntimeError", res);
		/* The region has likely moved: drop the cached buffer so
		 * the next .buffer read hands out a fresh one. */
		if (!JS_IsUndefined(inst->membuf)) {
			JS_DetachArrayBuffer(ctx, inst->membuf);
			JS_FreeValue(ctx, inst->membuf);
			inst->membuf = JS_UNDEFINED;
		}
		return JS_NewUint32(ctx, old_pages);
	}

	old_pages = mem->pages;
	if (mem->max_pages != 0 && old_pages + delta > mem->max_pages)
		return nsw_throw_named(ctx, "RuntimeError",
				       "memory.grow beyond maximum");
	{
		size_t nlen = (size_t)(old_pages + delta) * NSW_PAGE_SIZE;
		M3MemoryHeader *nhdr = realloc(mem->hdr,
					       sizeof(*nhdr) + (nlen ? nlen : 1));

		if (nhdr == NULL)
			return JS_ThrowOutOfMemory(ctx);
		memset((uint8_t *)(nhdr + 1) +
			       (size_t)old_pages * NSW_PAGE_SIZE, 0,
		       (size_t)delta * NSW_PAGE_SIZE);
		nhdr->length = nlen;
		mem->hdr = nhdr;
		mem->pages = old_pages + delta;
	}
	if (!JS_IsUndefined(mem->buf)) {
		JS_DetachArrayBuffer(ctx, mem->buf);
		JS_FreeValue(ctx, mem->buf);
		mem->buf = JS_UNDEFINED;
	}
	return JS_NewUint32(ctx, old_pages);
}

static JSValue nsw_memory_ctor(JSContext *ctx, JSValueConst new_target,
			       int argc, JSValueConst *argv)
{
	struct nsw_memory *mem;
	JSValue obj;
	uint32_t initial = 0, maximum = 0;

	if (argc < 1 || !JS_IsObject(argv[0]))
		return JS_ThrowTypeError(ctx,
				"WebAssembly.Memory needs a descriptor");
	{
		JSValue v = JS_GetPropertyStr(ctx, argv[0], "initial");
		if (JS_ToUint32(ctx, &initial, v)) {
			JS_FreeValue(ctx, v);
			return JS_EXCEPTION;
		}
		JS_FreeValue(ctx, v);
		v = JS_GetPropertyStr(ctx, argv[0], "maximum");
		if (!JS_IsUndefined(v) && JS_ToUint32(ctx, &maximum, v)) {
			JS_FreeValue(ctx, v);
			return JS_EXCEPTION;
		}
		JS_FreeValue(ctx, v);
	}
	if (initial > 32768)	/* 2 GiB; keep ColibriOS heap sane */
		return nsw_throw_named(ctx, "RuntimeError",
				       "initial memory too large");

	obj = JS_NewObjectClass(ctx, nsw_memory_class_id);
	if (JS_IsException(obj))
		return obj;
	(void)new_target;

	mem = calloc(1, sizeof(*mem));
	if (mem == NULL) {
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	mem->buf = JS_UNDEFINED;
	mem->pages = initial;
	mem->max_pages = maximum;
	mem->owns_region = 1;
	/* Header first, pages after it: the layout wasm3 expects, so this
	 * region can be handed straight to a runtime as imported memory. */
	mem->hdr = calloc(1, sizeof(*mem->hdr) +
			     (size_t)(initial ? initial : 1) * NSW_PAGE_SIZE);
	if (mem->hdr == NULL) {
		free(mem);
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	mem->hdr->length = (size_t)initial * NSW_PAGE_SIZE;
	JS_SetOpaque(obj, mem);
	return obj;
}

/* Wrap an instance's linear memory as a bound Memory object. */
static JSValue nsw_memory_bind(JSContext *ctx, JSValueConst inst_obj,
			       struct nsw_instance *inst)
{
	JSValue obj = JS_NewObjectClass(ctx, nsw_memory_class_id);
	struct nsw_memory *mem;

	if (JS_IsException(obj))
		return obj;
	mem = calloc(1, sizeof(*mem));
	if (mem == NULL) {
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	mem->buf = JS_UNDEFINED;
	mem->inst = inst;
	JS_SetOpaque(obj, mem);
	JS_DefinePropertyValueStr(ctx, obj, "__nsk_wasm_instance",
				  JS_DupValue(ctx, inst_obj), 0);
	return obj;
}

/* ------------------------------------------------------------------ */
/* Table                                                              */
/* ------------------------------------------------------------------ */

static JSValue nsw_call_m3_function(JSContext *ctx, JSValueConst inst_obj,
				    struct nsw_instance *inst,
				    IM3Function func,
				    int argc, JSValueConst *argv);

static JSValue nsw_export_call(JSContext *ctx, JSValueConst this_val,
			       int argc, JSValueConst *argv,
			       int magic, JSValue *func_data);

/* Wrap exported function #idx of an instance as a callable JS function.
 *
 * The two hidden tags are what makes Table.set() possible: a JIT hands us
 * `instance.exports.f` and we have to get back to the IM3Function behind
 * it. Reading them off the object beats reaching into the closure data. */
static JSValue nsw_make_export_fn(JSContext *ctx, JSValueConst inst_obj,
				  struct nsw_instance *inst, uint32_t idx)
{
	JSValue data[1];
	JSValue fn;

	data[0] = (JSValue)inst_obj;
	fn = JS_NewCFunctionData(ctx, nsw_export_call,
				 GetFunctionNumArgs(&inst->mod->functions[idx]),
				 (int)idx, 1, data);
	if (JS_IsException(fn))
		return fn;
	JS_DefinePropertyValueStr(ctx, fn, "__nsk_wasm_instance",
				  JS_DupValue(ctx, inst_obj), 0);
	JS_DefinePropertyValueStr(ctx, fn, "__nsk_wasm_funcidx",
				  JS_NewUint32(ctx, idx), 0);
	return fn;
}

/* The wasm function behind a wrapper made above, or NULL if this is not
 * one (a plain JS function, a non-function, a dead instance). */
static IM3Function nsw_func_from_js(JSContext *ctx, JSValueConst v,
				    struct nsw_instance **oinst)
{
	struct nsw_instance *inst;
	JSValue io, iv;
	uint32_t idx = 0;

	if (!JS_IsFunction(ctx, v))
		return NULL;
	io = JS_GetPropertyStr(ctx, v, "__nsk_wasm_instance");
	inst = JS_GetOpaque(io, nsw_instance_class_id);
	if (inst == NULL || inst->mod == NULL) {
		JS_FreeValue(ctx, io);
		return NULL;
	}
	iv = JS_GetPropertyStr(ctx, v, "__nsk_wasm_funcidx");
	if (JS_IsUndefined(iv) || JS_ToUint32(ctx, &idx, iv) ||
	    idx >= inst->mod->numFunctions) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		JS_FreeValue(ctx, iv);
		JS_FreeValue(ctx, io);
		return NULL;
	}
	JS_FreeValue(ctx, iv);
	JS_FreeValue(ctx, io);
	if (oinst != NULL)
		*oinst = inst;
	return &inst->mod->functions[idx];
}

static struct nsw_table *nsw_table_alloc(uint32_t initial, uint32_t max)
{
	struct nsw_table *tab = calloc(1, sizeof(*tab));
	uint32_t i;

	if (tab == NULL)
		return NULL;
	tab->refs = 1;
	tab->size = initial;
	tab->max = max;
	tab->funcs = calloc(initial ? initial : 1, sizeof(*tab->funcs));
	tab->jsrefs = malloc((initial ? initial : 1) * sizeof(*tab->jsrefs));
	if (tab->funcs == NULL || tab->jsrefs == NULL) {
		free(tab->funcs);
		free(tab->jsrefs);
		free(tab);
		return NULL;
	}
	for (i = 0; i < initial; i++)
		tab->jsrefs[i] = JS_UNDEFINED;
	return tab;
}

static void nsw_table_unref(JSRuntime *rt, struct nsw_table *tab)
{
	uint32_t i;

	if (tab == NULL || --tab->refs > 0)
		return;
	for (i = 0; i < tab->size; i++)
		JS_FreeValueRT(rt, tab->jsrefs[i]);
	for (i = 0; i < tab->nwriters; i++)
		JS_FreeValueRT(rt, tab->writers[i]);
	free(tab->writers);
	free(tab->bound);
	free(tab->jsrefs);
	free(tab->funcs);
	free(tab);
}

/* Make this module dispatch call_indirect through the table. */
static int nsw_table_bind_module(struct nsw_table *tab, IM3Module mod,
				 JSValueConst inst_obj)
{
	struct nsw_bound *nb = realloc(tab->bound,
				       (tab->nbound + 1) * sizeof(*nb));

	if (nb == NULL)
		return -1;
	tab->bound = nb;
	tab->bound[tab->nbound].mod = mod;
	tab->bound[tab->nbound].inst_obj = inst_obj;
	tab->nbound++;
	tab->refs++;

	mod->table0 = tab->funcs;
	mod->table0Size = tab->size;
	mod->table0Foreign = true;
	return 0;
}

static void nsw_table_unbind_module(JSRuntime *rt, struct nsw_table *tab,
				    IM3Module mod)
{
	uint32_t i;

	if (tab == NULL)
		return;
	for (i = 0; i < tab->nbound; i++) {
		if (tab->bound[i].mod != mod)
			continue;
		tab->bound[i] = tab->bound[--tab->nbound];
		nsw_table_unref(rt, tab);
		return;
	}
}

static int nsw_table_add_writer(JSContext *ctx, struct nsw_table *tab,
				JSValueConst inst_obj)
{
	JSValue *nw = realloc(tab->writers,
			      (tab->nwriters + 1) * sizeof(*nw));

	if (nw == NULL)
		return -1;
	tab->writers = nw;
	tab->writers[tab->nwriters++] = JS_DupValue(ctx, inst_obj);
	return 0;
}

/*
 * Take note of the element segments a module just wrote into a table it
 * does not own: those slots now point at that module's code, so the table
 * pins the instance, and any wrapper cached for a slot it overwrote is
 * stale and has to be rebuilt on the next get().
 */
static int nsw_table_note_elements(JSContext *ctx, struct nsw_table *tab,
				   IM3Module mod, JSValueConst inst_obj)
{
	int mine = 0;
	uint32_t i;

	if (mod->functions == NULL)
		return 0;
	for (i = 0; i < tab->size; i++) {
		IM3Function f = tab->funcs[i];

		if (f == NULL || f < mod->functions ||
		    f >= mod->functions + mod->numFunctions)
			continue;
		JS_FreeValue(ctx, tab->jsrefs[i]);
		tab->jsrefs[i] = JS_UNDEFINED;
		mine = 1;
	}
	if (!mine)
		return 0;
	return nsw_table_add_writer(ctx, tab, inst_obj);
}

/* Resize, re-pointing every module that dispatches through the array. */
static int nsw_table_resize(struct nsw_table *tab, uint32_t newsize)
{
	IM3Function *nf;
	JSValue *nr;
	uint32_t i;

	nf = realloc(tab->funcs, (newsize ? newsize : 1) * sizeof(*nf));
	if (nf == NULL)
		return -1;
	tab->funcs = nf;
	/* Re-point before anything else can fail: the old pointer is gone
	 * the moment realloc returns, and a bound module still holding it
	 * would dispatch into freed memory. */
	for (i = 0; i < tab->nbound; i++)
		tab->bound[i].mod->table0 = tab->funcs;

	nr = realloc(tab->jsrefs, (newsize ? newsize : 1) * sizeof(*nr));
	if (nr == NULL)
		return -1;
	tab->jsrefs = nr;

	for (i = tab->size; i < newsize; i++) {
		tab->funcs[i] = NULL;
		tab->jsrefs[i] = JS_UNDEFINED;
	}
	tab->size = newsize;
	for (i = 0; i < tab->nbound; i++)
		tab->bound[i].mod->table0Size = newsize;
	return 0;
}

static void nsw_table_finalizer(JSRuntime *rt, JSValueConst val)
{
	nsw_table_unref(rt, JS_GetOpaque(val, nsw_table_class_id));
}

static void nsw_table_mark(JSRuntime *rt, JSValueConst val,
			   JS_MarkFunc *mark_func)
{
	struct nsw_table *tab = JS_GetOpaque(val, nsw_table_class_id);
	uint32_t i;

	if (tab == NULL)
		return;
	for (i = 0; i < tab->size; i++)
		JS_MarkValue(rt, tab->jsrefs[i], mark_func);
	for (i = 0; i < tab->nwriters; i++)
		JS_MarkValue(rt, tab->writers[i], mark_func);
}

static JSClassDef nsw_table_class = {
	"Table",
	.finalizer = nsw_table_finalizer,
	.gc_mark = nsw_table_mark,
};

static JSValue nsw_table_get(JSContext *ctx, JSValueConst this_val,
			     int argc, JSValueConst *argv)
{
	struct nsw_table *tab = JS_GetOpaque2(ctx, this_val,
					      nsw_table_class_id);
	uint32_t idx = 0, i;

	if (tab == NULL)
		return JS_EXCEPTION;
	if (argc < 1 || JS_ToUint32(ctx, &idx, argv[0]))
		return JS_EXCEPTION;
	if (idx >= tab->size)
		return JS_ThrowRangeError(ctx, "table index out of range");

	if (JS_IsFunction(ctx, tab->jsrefs[idx]))
		return JS_DupValue(ctx, tab->jsrefs[idx]);
	if (tab->funcs[idx] == NULL)
		return JS_NULL;

	/* An element segment put it there, so no JS wrapper exists yet.
	 * Find which bound module the M3Function belongs to -- they live in
	 * that module's contiguous functions[] array -- and build one. */
	for (i = 0; i < tab->nbound; i++) {
		IM3Module m = tab->bound[i].mod;
		struct nsw_instance *inst;
		uint32_t fi;
		JSValue fn;

		if (m == NULL || m->functions == NULL)
			continue;
		if (tab->funcs[idx] < m->functions ||
		    tab->funcs[idx] >= m->functions + m->numFunctions)
			continue;
		inst = JS_GetOpaque(tab->bound[i].inst_obj,
				    nsw_instance_class_id);
		if (inst == NULL)
			continue;
		fi = (uint32_t)(tab->funcs[idx] - m->functions);
		fn = nsw_make_export_fn(ctx, tab->bound[i].inst_obj, inst, fi);
		if (JS_IsException(fn))
			return fn;
		tab->jsrefs[idx] = JS_DupValue(ctx, fn);
		return fn;
	}
	return JS_NULL;
}

static JSValue nsw_table_set(JSContext *ctx, JSValueConst this_val,
			     int argc, JSValueConst *argv)
{
	struct nsw_table *tab = JS_GetOpaque2(ctx, this_val,
					      nsw_table_class_id);
	IM3Function func;
	uint32_t idx = 0;

	if (tab == NULL)
		return JS_EXCEPTION;
	if (argc < 1 || JS_ToUint32(ctx, &idx, argv[0]))
		return JS_EXCEPTION;
	if (idx >= tab->size)
		return JS_ThrowRangeError(ctx, "table index out of range");

	if (argc < 2 || JS_IsNull(argv[1]) || JS_IsUndefined(argv[1])) {
		tab->funcs[idx] = NULL;
		JS_FreeValue(ctx, tab->jsrefs[idx]);
		tab->jsrefs[idx] = JS_UNDEFINED;
		return JS_UNDEFINED;
	}

	func = nsw_func_from_js(ctx, argv[1], NULL);
	if (func == NULL)
		return JS_ThrowTypeError(ctx, "WebAssembly.Table.set takes an "
					 "exported wasm function or null");
	tab->funcs[idx] = func;
	/* The wrapper pins the instance that owns the code, which is the
	 * only thing keeping the IM3Function above alive. */
	JS_FreeValue(ctx, tab->jsrefs[idx]);
	tab->jsrefs[idx] = JS_DupValue(ctx, argv[1]);
	return JS_UNDEFINED;
}

static JSValue nsw_table_grow(JSContext *ctx, JSValueConst this_val,
			      int argc, JSValueConst *argv)
{
	struct nsw_table *tab = JS_GetOpaque2(ctx, this_val,
					      nsw_table_class_id);
	uint32_t delta = 0, old;

	if (tab == NULL)
		return JS_EXCEPTION;
	if (argc > 0 && JS_ToUint32(ctx, &delta, argv[0]))
		return JS_EXCEPTION;

	old = tab->size;
	if (delta == 0)
		return JS_NewUint32(ctx, old);
	if (old + delta < old || old + delta > NSW_MAX_TABLE ||
	    (tab->max != 0 && old + delta > tab->max))
		return nsw_throw_named(ctx, "RuntimeError",
				       "table.grow beyond maximum");
	if (nsw_table_resize(tab, old + delta) != 0)
		return JS_ThrowOutOfMemory(ctx);
	return JS_NewUint32(ctx, old);
}

static JSValue nsw_table_get_length(JSContext *ctx, JSValueConst this_val)
{
	struct nsw_table *tab = JS_GetOpaque2(ctx, this_val,
					      nsw_table_class_id);

	if (tab == NULL)
		return JS_EXCEPTION;
	return JS_NewUint32(ctx, tab->size);
}

static JSValue nsw_table_ctor(JSContext *ctx, JSValueConst new_target,
			      int argc, JSValueConst *argv)
{
	uint32_t initial = 0, maximum = 0;
	struct nsw_table *tab;
	JSValue obj, v;

	(void)new_target;
	if (argc < 1 || !JS_IsObject(argv[0]))
		return JS_ThrowTypeError(ctx,
				"WebAssembly.Table needs a descriptor");

	v = JS_GetPropertyStr(ctx, argv[0], "element");
	if (!JS_IsUndefined(v)) {
		const char *e = JS_ToCString(ctx, v);
		int ok = e != NULL && (strcmp(e, "anyfunc") == 0 ||
				       strcmp(e, "funcref") == 0);

		JS_FreeCString(ctx, e);
		JS_FreeValue(ctx, v);
		if (!ok)
			return JS_ThrowTypeError(ctx, "WebAssembly.Table "
					"element must be anyfunc");
	} else {
		JS_FreeValue(ctx, v);
	}

	v = JS_GetPropertyStr(ctx, argv[0], "initial");
	if (JS_ToUint32(ctx, &initial, v)) {
		JS_FreeValue(ctx, v);
		return JS_EXCEPTION;
	}
	JS_FreeValue(ctx, v);
	v = JS_GetPropertyStr(ctx, argv[0], "maximum");
	if (!JS_IsUndefined(v) && JS_ToUint32(ctx, &maximum, v)) {
		JS_FreeValue(ctx, v);
		return JS_EXCEPTION;
	}
	JS_FreeValue(ctx, v);

	if (initial > NSW_MAX_TABLE)
		return nsw_throw_named(ctx, "RuntimeError",
				       "initial table too large");

	obj = JS_NewObjectClass(ctx, nsw_table_class_id);
	if (JS_IsException(obj))
		return obj;
	tab = nsw_table_alloc(initial, maximum);
	if (tab == NULL) {
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	JS_SetOpaque(obj, tab);
	return obj;
}

/*
 * Publish an instance's OWN table as a JS Table object.
 *
 * The array is taken over rather than copied: the module is re-pointed at
 * the Table's array so a later set() reaches running code, exactly as it
 * would for an imported table. Both paths then have one representation.
 */
static JSValue nsw_table_bind(JSContext *ctx, JSValueConst inst_obj,
			      struct nsw_instance *inst)
{
	JSValue obj = JS_NewObjectClass(ctx, nsw_table_class_id);
	uint32_t n = inst->mod->table0Size;
	struct nsw_table *tab;

	if (JS_IsException(obj))
		return obj;
	tab = nsw_table_alloc(n, 0);
	if (tab == NULL) {
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	if (n > 0 && inst->mod->table0 != NULL)
		memcpy(tab->funcs, inst->mod->table0,
		       (size_t)n * sizeof(*tab->funcs));
	m3_Free(inst->mod->table0);
	if (nsw_table_bind_module(tab, inst->mod, inst_obj) != 0) {
		nsw_table_unref(JS_GetRuntime(ctx), tab);
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	inst->table = tab;
	JS_SetOpaque(obj, tab);
	JS_DefinePropertyValueStr(ctx, obj, "__nsk_wasm_instance",
				  JS_DupValue(ctx, inst_obj), 0);
	return obj;
}

/* ------------------------------------------------------------------ */
/* Global (JS-side box only)                                          */
/* ------------------------------------------------------------------ */

static void nsw_global_finalizer(JSRuntime *rt, JSValueConst val)
{
	struct nsw_global *g = JS_GetOpaque(val, nsw_global_class_id);

	if (g == NULL)
		return;
	JS_FreeValueRT(rt, g->value);
	free(g);
}

static void nsw_global_mark(JSRuntime *rt, JSValueConst val,
			    JS_MarkFunc *mark_func)
{
	struct nsw_global *g = JS_GetOpaque(val, nsw_global_class_id);

	if (g != NULL)
		JS_MarkValue(rt, g->value, mark_func);
}

static JSClassDef nsw_global_class = {
	"Global",
	.finalizer = nsw_global_finalizer,
	.gc_mark = nsw_global_mark,
};

static JSValue nsw_global_ctor(JSContext *ctx, JSValueConst new_target,
			       int argc, JSValueConst *argv)
{
	struct nsw_global *g;
	JSValue obj;

	(void)new_target;
	obj = JS_NewObjectClass(ctx, nsw_global_class_id);
	if (JS_IsException(obj))
		return obj;
	g = calloc(1, sizeof(*g));
	if (g == NULL) {
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	g->value = (argc >= 2) ? JS_DupValue(ctx, argv[1]) : JS_NewInt32(ctx, 0);
	g->mutable_ = 0;
	if (argc >= 1 && JS_IsObject(argv[0])) {
		JSValue m = JS_GetPropertyStr(ctx, argv[0], "mutable");
		g->mutable_ = JS_ToBool(ctx, m);
		JS_FreeValue(ctx, m);
	}
	JS_SetOpaque(obj, g);
	return obj;
}

static JSValue nsw_global_get_value(JSContext *ctx, JSValueConst this_val)
{
	struct nsw_global *g = JS_GetOpaque2(ctx, this_val,
					     nsw_global_class_id);

	if (g == NULL)
		return JS_EXCEPTION;
	return JS_DupValue(ctx, g->value);
}

static JSValue nsw_global_set_value(JSContext *ctx, JSValueConst this_val,
				    JSValueConst v)
{
	struct nsw_global *g = JS_GetOpaque2(ctx, this_val,
					     nsw_global_class_id);

	if (g == NULL)
		return JS_EXCEPTION;
	if (!g->mutable_)
		return JS_ThrowTypeError(ctx, "immutable WebAssembly.Global");
	JS_FreeValue(ctx, g->value);
	g->value = JS_DupValue(ctx, v);
	return JS_UNDEFINED;
}

/* ------------------------------------------------------------------ */
/* Module                                                             */
/* ------------------------------------------------------------------ */

static void nsw_module_finalizer(JSRuntime *rt, JSValueConst val)
{
	struct nsw_module *m = JS_GetOpaque(val, nsw_module_class_id);

	(void)rt;
	if (m == NULL)
		return;
	free(m->bytes);
	free(m);
}

static JSClassDef nsw_module_class = {
	"Module",
	.finalizer = nsw_module_finalizer,
};

/* Parse-validate bytes with a throwaway environment. NULL result = OK. */
static M3Result nsw_validate_bytes(const uint8_t *bytes, size_t len)
{
	IM3Environment env = m3_NewEnvironment();
	IM3Module mod = NULL;
	M3Result res;

	if (env == NULL)
		return m3Err_mallocFailed;
	res = m3_ParseModule(env, &mod, bytes, (uint32_t)len);
	if (mod != NULL)
		m3_FreeModule(mod);
	m3_FreeEnvironment(env);
	return res;
}

static JSValue nsw_module_from_bytes(JSContext *ctx, const uint8_t *bytes,
				     size_t len)
{
	struct nsw_module *m;
	JSValue obj;
	M3Result res;

	res = nsw_validate_bytes(bytes, len);
	/* HUNTING google maps: its vector renderer (the `mapcore` module) is
	 * WebAssembly, and nothing here has ever said whether the module
	 * compiles, instantiates or runs. */
	{
		extern void nsk_log(const char *);
		char b[160];

		snprintf(b, sizeof(b), "WASM compile bytes=%u %s\n",
			 (unsigned)len, res ? res : "ok");
		nsk_log(b);
	}
	if (res != NULL)
		return nsw_throw_named(ctx, "CompileError", res);

	obj = JS_NewObjectClass(ctx, nsw_module_class_id);
	if (JS_IsException(obj))
		return obj;
	m = calloc(1, sizeof(*m));
	if (m == NULL) {
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	m->bytes = malloc(len ? len : 1);
	if (m->bytes == NULL) {
		free(m);
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	memcpy(m->bytes, bytes, len);
	m->len = len;
	JS_SetOpaque(obj, m);
	return obj;
}

static JSValue nsw_module_ctor(JSContext *ctx, JSValueConst new_target,
			       int argc, JSValueConst *argv)
{
	uint8_t *bytes;
	size_t len;

	(void)new_target;
	if (argc < 1 ||
	    (bytes = nsw_get_bytes(ctx, argv[0], &len)) == NULL)
		return JS_ThrowTypeError(ctx,
				"WebAssembly.Module needs a BufferSource");
	return nsw_module_from_bytes(ctx, bytes, len);
}

/* ------------------------------------------------------------------ */
/* import trampoline                                                  */
/* ------------------------------------------------------------------ */

/* Store what a JS import returned into the raw-call return slots.  A
 * single value goes straight in; a multi-value import has to hand back an
 * array-like of exactly numRets entries, which is what the JS API's
 * "iterable" rule comes to for everything a toolchain actually emits.
 * Returns -1 with a pending exception. */
static int nsw_store_rets(JSContext *ctx, IM3FuncType ft, JSValueConst ret,
			  uint64_t *sp)
{
	unsigned nrets = ft->numRets;
	JSValue lenv;
	uint32_t len;
	unsigned i;

	if (nrets == 0)
		return 0;
	if (nrets == 1)
		return nsw_js_to_wasm(ctx, ft->types[0], ret, &sp[0]);

	if (!JS_IsObject(ret)) {
		JS_ThrowTypeError(ctx, "wasm import returning %u values must "
				  "return an array", nrets);
		return -1;
	}
	lenv = JS_GetPropertyStr(ctx, ret, "length");
	if (JS_IsException(lenv))
		return -1;
	if (JS_ToUint32(ctx, &len, lenv)) {
		JS_FreeValue(ctx, lenv);
		return -1;
	}
	JS_FreeValue(ctx, lenv);
	if (len != nrets) {
		JS_ThrowTypeError(ctx, "wasm import returned %u values, "
				  "expected %u", (unsigned)len, nrets);
		return -1;
	}
	for (i = 0; i < nrets; i++) {
		JSValue elem = JS_GetPropertyUint32(ctx, ret, i);
		int rc;

		if (JS_IsException(elem))
			return -1;
		rc = nsw_js_to_wasm(ctx, ft->types[i], elem, &sp[i]);
		JS_FreeValue(ctx, elem);
		if (rc)
			return -1;
	}
	return 0;
}

static const void *nsw_rawcall(IM3Runtime rt, IM3ImportContext ictx,
			       uint64_t *sp, void *mem)
{
	struct nsw_tramp *t = ictx->userdata;
	struct nsw_instance *inst = t->inst;
	JSContext *ctx = inst->ctx;
	IM3FuncType ft = ictx->function->funcType;
	unsigned nrets = ft->numRets;
	unsigned nargs = ft->numArgs;
	JSValue argv_stack[8];
	JSValue *argv = argv_stack;
	JSValue ret;
	unsigned i;

	(void)rt;
	(void)mem;

	if (nargs > 8) {
		argv = malloc(nargs * sizeof(*argv));
		if (argv == NULL)
			return m3Err_mallocFailed;
	}
	/* stack layout for raw imports: return slots first, then args,
	 * one 64-bit slot each (see m3ApiReturnType/m3ApiGetArg) */
	for (i = 0; i < nargs; i++)
		argv[i] = nsw_wasm_to_js(ctx, ft->types[nrets + i],
					 &sp[nrets + i]);

	ret = JS_Call(ctx, t->fn, JS_UNDEFINED, (int)nargs, argv);

	for (i = 0; i < nargs; i++)
		JS_FreeValue(ctx, argv[i]);
	if (argv != argv_stack)
		free(argv);

	if (JS_IsException(ret)) {
		if (!inst->has_pending) {
			inst->pending_exc = JS_GetException(ctx);
			inst->has_pending = 1;
		} else {
			JS_FreeValue(ctx, JS_GetException(ctx));
		}
		return nsw_err_js_exception;
	}

	if (nsw_store_rets(ctx, ft, ret, sp)) {
		JS_FreeValue(ctx, ret);
		if (!inst->has_pending) {
			inst->pending_exc = JS_GetException(ctx);
			inst->has_pending = 1;
		}
		return nsw_err_js_exception;
	}
	JS_FreeValue(ctx, ret);
	return m3Err_none;
}

/* Type char for a wasm value type; '?' for anything wasm3 would not
 * recognise, which turns into a LinkError rather than an OOB read. */
static char nsw_type_char(uint8_t type)
{
	static const char code[] = { 'v', 'i', 'I', 'f', 'F' };

	return type < sizeof(code) ? code[type] : '?';
}

/* "i(If)" style signature for m3_LinkRawFunctionEx.  A multi-value import
 * gets one char per result -- SignatureToFuncType reads everything before
 * the '(' as a return, so "iI(f)" is (f32) -> (i32, i64).  Returns -1 if
 * the buffer is too small. */
static int nsw_signature(IM3FuncType ft, char *buf, size_t bufsz)
{
	size_t need = (ft->numRets ? ft->numRets : 1) + ft->numArgs + 3;
	size_t p = 0;
	unsigned i;

	if (bufsz < need)
		return -1;

	if (ft->numRets == 0) {
		buf[p++] = 'v';
	} else {
		for (i = 0; i < ft->numRets; i++)
			buf[p++] = nsw_type_char(ft->types[i]);
	}
	buf[p++] = '(';
	for (i = 0; i < ft->numArgs; i++)
		buf[p++] = nsw_type_char(ft->types[ft->numRets + i]);
	buf[p++] = ')';
	buf[p] = '\0';
	return 0;
}

/* ------------------------------------------------------------------ */
/* Instance                                                           */
/* ------------------------------------------------------------------ */

static void nsw_instance_finalizer(JSRuntime *rt, JSValueConst val)
{
	struct nsw_instance *inst = JS_GetOpaque(val, nsw_instance_class_id);
	size_t i;

	if (inst == NULL)
		return;
	for (i = 0; i < inst->ntramps; i++) {
		JS_FreeValueRT(rt, inst->tramps[i]->fn);
		free(inst->tramps[i]);
	}
	free(inst->tramps);
	JS_FreeValueRT(rt, inst->pending_exc);
	JS_FreeValueRT(rt, inst->membuf);
	/* Before m3_FreeRuntime, which frees the module this binding names. */
	if (inst->table != NULL && inst->mod != NULL)
		nsw_table_unbind_module(rt, inst->table, inst->mod);
	inst->table = NULL;
	/* Out of the share ring first: a peer that grows after this free
	 * must not try to re-point a dead runtime. The sharers pin the owner
	 * (memowner_obj), so the owner is always the last one out. */
	if (inst->rt != NULL && inst->rt->memShareRing != NULL) {
		IM3Runtime p = inst->rt->memShareRing;

		while (p != inst->rt && p->memShareRing != NULL &&
		       p->memShareRing != inst->rt)
			p = p->memShareRing;
		if (p->memShareRing == inst->rt)
			p->memShareRing = inst->rt->memShareRing;
		if (p->memShareRing == p)
			p->memShareRing = NULL;
		inst->rt->memShareRing = NULL;
	}
	/* A shared region belongs to the instance that created it. */
	if (inst->mem_shared && inst->rt != NULL)
		inst->rt->memory.mallocated = NULL;
	JS_FreeValueRT(rt, inst->memowner_obj);
	if (inst->rt != NULL) {
		/* frees loaded modules too */
		m3_FreeRuntime(inst->rt);
		if (!inst->loaded && inst->mod != NULL)
			m3_FreeModule(inst->mod);
	} else if (inst->mod != NULL) {
		m3_FreeModule(inst->mod);
	}
	/* inst->env is the shared environment -- see nsw_shared_env(). */
	free(inst->wasm_copy);
	free(inst);
}

static void nsw_instance_mark(JSRuntime *rt, JSValueConst val,
			      JS_MarkFunc *mark_func)
{
	struct nsw_instance *inst = JS_GetOpaque(val, nsw_instance_class_id);
	size_t i;

	if (inst == NULL)
		return;
	for (i = 0; i < inst->ntramps; i++)
		JS_MarkValue(rt, inst->tramps[i]->fn, mark_func);
	JS_MarkValue(rt, inst->pending_exc, mark_func);
	JS_MarkValue(rt, inst->membuf, mark_func);
	JS_MarkValue(rt, inst->memowner_obj, mark_func);
}

static JSClassDef nsw_instance_class = {
	"Instance",
	.finalizer = nsw_instance_finalizer,
	.gc_mark = nsw_instance_mark,
};

/*
 * An instance sharing another's linear memory holds a pointer into that
 * region, and the owner's memory.grow reallocs it.  Re-read the owner's
 * view before entering wasm: m3_Call starts from runtime->memory, and the
 * compiled code re-reads memory->mallocated after every call.
 */
static void nsw_sync_shared_memory(struct nsw_instance *inst)
{
	struct nsw_instance *owner;

	if (!inst->mem_shared)
		return;
	owner = JS_GetOpaque(inst->memowner_obj, nsw_instance_class_id);
	if (owner == NULL || owner->rt == NULL)
		return;
	inst->rt->memory.mallocated = owner->rt->memory.mallocated;
	inst->rt->memory.numPages = owner->rt->memory.numPages;
	inst->rt->memory.maxPages = owner->rt->memory.maxPages;
}

/*
 * Name a trap. wasm3 clears the backtrace at the start of every m3_Call and
 * fills it while the trap unwinds, so reading it straight after the call
 * gives the frames that were live -- innermost first.
 */
static void nsw_log_trap(struct nsw_instance *inst, const char *res)
{
	extern void nsk_log(const char *);
	IM3BacktraceInfo bt;
	IM3BacktraceFrame f;
	char b[260];
	int depth = 0;

	snprintf(b, sizeof(b), "WASMTRAP %.120s pages=%u\n",
		 res != NULL ? res : "?",
		 inst->rt != NULL ? (unsigned)inst->rt->memory.numPages : 0u);
	nsk_log(b);

	if (inst->rt == NULL)
		return;
	bt = m3_GetBacktrace(inst->rt);
	if (bt == NULL)
		return;
	for (f = bt->frames; f != NULL && depth < 16; f = f->next, depth++) {
		const char *name = f->function != NULL ?
			m3_GetFunctionName(f->function) : NULL;

		snprintf(b, sizeof(b), "WASMTRAP   #%d %.180s +0x%x\n",
			 depth, name != NULL ? name : "<unnamed>",
			 (unsigned)f->moduleOffset);
		nsk_log(b);
	}
	if (bt->lastFrame == (IM3BacktraceFrame)M3_BACKTRACE_TRUNCATED)
		nsk_log("WASMTRAP   ...truncated\n");
}

/* Call an m3 function with JS args; shared by exports and table.get. */
static JSValue nsw_call_m3_function(JSContext *ctx, JSValueConst inst_obj,
				    struct nsw_instance *inst,
				    IM3Function func,
				    int argc, JSValueConst *argv)
{
	unsigned nargs = GetFunctionNumArgs(func);
	unsigned nrets = GetFunctionNumReturns(func);
	uint64_t slots[16];
	const void *ptrs[16];
	M3MemoryHeader *hdr;
	IM3Runtime saved_rt = NULL;
	void *saved_stack = NULL;
	uint32_t pages_before;
	M3Result res;
	unsigned i;

	(void)inst_obj;

	if (nargs > 16 || nrets > 16)
		return JS_ThrowTypeError(ctx, "too many wasm args/returns");

	nsw_sync_shared_memory(inst);
	pages_before = inst->rt != NULL ? inst->rt->memory.numPages : 0;

	/* WASMCALL: every entry into wasm from JS, by name.
	 *
	 * When a page's wasm goes quiet, the question that decides where to
	 * look is whether the page has STOPPED calling in, or is calling in
	 * and getting nothing done. The import trace cannot answer it -- no
	 * imports is exactly what both look like. */
	{
		extern void nsk_log(const char *);
		static unsigned long n_call;
		unsigned long k = ++n_call;

		if (k <= 60 || (k % 500) == 0) {
			const char *nm = m3_GetFunctionName(func);
			char b[160];

			snprintf(b, sizeof(b), "WASMCALL #%lu %.90s\n",
				 k, nm != NULL ? nm : "<unnamed>");
			nsk_log(b);
		}
	}

	/*
	 * The memory header carries the interpreter's stack limit -- every
	 * op in m3_exec.h checks _sp against _mem->maxStack -- and instances
	 * that share a region share that header too.  Stamp our own runtime's
	 * bounds for the duration of this call, then put back whatever was
	 * there: wasm belonging to another instance may be suspended further
	 * down the C stack (a JIT module calling back into the main module
	 * through a JS import does exactly that), and on the way out it has
	 * to see its own limit again.  Without this a shared-memory call
	 * measures its stack against a foreign one and traps as an overflow.
	 */
	hdr = inst->rt->memory.mallocated;
	if (hdr != NULL) {
		saved_rt = hdr->runtime;
		saved_stack = hdr->maxStack;
		hdr->runtime = inst->rt;
		hdr->maxStack = (m3slot_t *)inst->rt->stack +
				inst->rt->numStackSlots;
	}

	for (i = 0; i < nargs; i++) {
		JSValue v = (int)i < argc ? argv[i] : JS_UNDEFINED;

		if (nsw_js_to_wasm(ctx, GetFunctionArgType(func, i), v,
				   &slots[i]))
			return JS_EXCEPTION;
		ptrs[i] = &slots[i];
	}

	res = m3_Call(func, nargs, ptrs);
	if (res == NULL && nrets > 0) {
		for (i = 0; i < nrets; i++)
			ptrs[i] = &slots[i];
		res = m3_GetResults(func, nrets, ptrs);
	}

	if (hdr != NULL && saved_rt != NULL) {
		/* Restore onto the CURRENT header: the call may have grown
		 * memory, which reallocs the region and moves it. */
		M3MemoryHeader *now = inst->rt->memory.mallocated;

		if (now != NULL) {
			now->runtime = saved_rt;
			now->maxStack = saved_stack;
		}
	}

	/* Whatever ran may have grown memory from inside wasm: invalidate
	 * the cached buffer if the region moved, so stale HEAP views detach
	 * rather than dangle. */
	if (!JS_IsUndefined(inst->membuf)) {
		uint32_t size = 0;
		uint8_t *ptr = nsw_runtime_mem(inst->rt, &size);

		if (ptr != inst->membuf_ptr || size != inst->membuf_len) {
			JS_DetachArrayBuffer(ctx, inst->membuf);
			JS_FreeValue(ctx, inst->membuf);
			inst->membuf = JS_UNDEFINED;
		}
	}

	/* memory.grow from inside wasm goes nowhere near this binding, so the
	 * only place it can be seen is the page count either side of a call.
	 * An emulator sizing its guest RAM does this once, early; a trap just
	 * after one is a different story from a trap without one. */
	if (inst->rt != NULL && inst->rt->memory.numPages != pages_before) {
		extern void nsk_log(const char *);
		char b[120];

		snprintf(b, sizeof(b), "WASMMEM grow %u -> %u pages (%u KiB)\n",
			 (unsigned)pages_before,
			 (unsigned)inst->rt->memory.numPages,
			 (unsigned)(inst->rt->memory.numPages * 64));
		nsk_log(b);
	}

	if (res != NULL) {
		if (inst->has_pending) {
			JSValue exc = inst->pending_exc;

			inst->pending_exc = JS_UNDEFINED;
			inst->has_pending = 0;
			return JS_Throw(ctx, exc);
		}
		nsw_log_trap(inst, res);
		return nsw_throw_named(ctx, "RuntimeError", res);
	}

	if (nrets == 0)
		return JS_UNDEFINED;
	if (nrets == 1)
		return nsw_wasm_to_js(ctx, GetFunctionReturnType(func, 0),
				      &slots[0]);
	{
		JSValue arr = JS_NewArray(ctx);

		for (i = 0; i < nrets; i++)
			JS_SetPropertyUint32(ctx, arr, i,
				nsw_wasm_to_js(ctx,
					GetFunctionReturnType(func, i),
					&slots[i]));
		return arr;
	}
}

/* Exported function call; magic = function index, func_data[0] = instance */
static JSValue nsw_export_call(JSContext *ctx, JSValueConst this_val,
			       int argc, JSValueConst *argv,
			       int magic, JSValue *func_data)
{
	struct nsw_instance *inst =
		JS_GetOpaque(func_data[0], nsw_instance_class_id);
	IM3Function func;

	(void)this_val;
	if (inst == NULL || inst->mod == NULL ||
	    (uint32_t)magic >= inst->mod->numFunctions)
		return JS_ThrowTypeError(ctx, "wasm instance is gone");
	func = &inst->mod->functions[magic];
	return nsw_call_m3_function(ctx, func_data[0], inst, func,
				    argc, argv);
}

/*
 * The core of instantiate: build a runtime, link imports from importObj,
 * run the start function and hand back the Instance object.
 */
static JSValue nsw_instantiate(JSContext *ctx, const uint8_t *bytes,
			       size_t len, JSValueConst importObj)
{
	struct nsw_instance *inst;
	JSValue inst_obj, exports;
	M3Result res;
	uint32_t i;

	inst = calloc(1, sizeof(*inst));
	if (inst == NULL)
		return JS_ThrowOutOfMemory(ctx);
	inst->ctx = ctx;
	inst->pending_exc = JS_UNDEFINED;
	inst->membuf = JS_UNDEFINED;
	inst->memowner_obj = JS_UNDEFINED;

	inst_obj = JS_NewObjectClass(ctx, nsw_instance_class_id);
	if (JS_IsException(inst_obj)) {
		free(inst);
		return inst_obj;
	}
	JS_SetOpaque(inst_obj, inst);

	inst->env = nsw_shared_env();
	inst->rt = inst->env ?
		m3_NewRuntime(inst->env, NSW_M3_STACK, NULL) : NULL;
	if (inst->rt == NULL) {
		JS_FreeValue(ctx, inst_obj);
		return JS_ThrowOutOfMemory(ctx);
	}

	/* m3 keeps pointing into the wasm image for the whole life of the
	 * module (function bodies, init expressions, data segments), so
	 * parse from a copy the Instance owns rather than the caller's
	 * buffer, which JS may collect or detach. */
	inst->wasm_copy = malloc(len ? len : 1);
	if (inst->wasm_copy == NULL) {
		JS_FreeValue(ctx, inst_obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	memcpy(inst->wasm_copy, bytes, len);

	res = m3_ParseModule(inst->env, &inst->mod, inst->wasm_copy,
			     (uint32_t)len);
	{
		extern void nsk_log(const char *);
		char b[160];

		snprintf(b, sizeof(b), "WASM parse bytes=%u %s\n",
			 (unsigned)len, res ? res : "ok");
		nsk_log(b);
	}
	if (res != NULL) {
		JS_FreeValue(ctx, inst_obj);
		return nsw_throw_named(ctx, "CompileError", res);
	}

	/* ---- imported memory ----
	 *
	 * Must happen BEFORE m3_LoadModule: that is what runs InitMemory (a
	 * no-op for an imported memory, by design) and then writes the data
	 * segments into whatever region the runtime has. */
	if (inst->mod->memoryImported) {
		JSValue modv, memv;
		struct nsw_memory *mem;
		const char *mname = inst->mod->memoryImport.moduleUtf8;
		const char *fname = inst->mod->memoryImport.fieldUtf8;

		if (!JS_IsObject(importObj)) {
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError",
				"module imports memory but no import object "
				"was given");
		}
		modv = JS_GetPropertyStr(ctx, importObj,
					 mname ? mname : "env");
		memv = JS_IsObject(modv) ?
			JS_GetPropertyStr(ctx, modv,
					  fname ? fname : "memory") :
			JS_UNDEFINED;
		JS_FreeValue(ctx, modv);

		mem = JS_GetOpaque(memv, nsw_memory_class_id);
		if (mem == NULL) {
			JS_FreeValue(ctx, memv);
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError",
				"imported memory is not a WebAssembly.Memory");
		}
		if (mem->inst != NULL) {
			/* Already another instance's linear memory. Share the
			 * region rather than refuse: an Emscripten-style JIT
			 * (v86's recompiler) instantiates module after module
			 * against the main module's exported memory, and they
			 * are only useful if they see the same bytes.
			 *
			 * The owner keeps the region; we only point at it, and
			 * hand it back before m3_FreeRuntime so it is not
			 * freed twice. */
			struct nsw_instance *owner = mem->inst;
			JSValue owner_obj;

			if (owner->rt == NULL ||
			    owner->rt->memory.mallocated == NULL) {
				JS_FreeValue(ctx, memv);
				JS_FreeValue(ctx, inst_obj);
				return nsw_throw_named(ctx, "LinkError",
					"imported memory has no region");
			}
			owner_obj = JS_GetPropertyStr(ctx, memv,
						      "__nsk_wasm_instance");
			inst->rt->memory.mallocated =
				owner->rt->memory.mallocated;
			inst->rt->memory.numPages = owner->rt->memory.numPages;
			inst->rt->memory.maxPages = owner->rt->memory.maxPages;
			/* Do NOT stamp the shared header here: the owner may be
			 * SUSPENDED inside an import right now (v86 instantiates
			 * its JIT modules synchronously from codegen_finalize),
			 * and it will resume against whatever is in the header.
			 * The stamp happens around m3_RunStart below, bracketed,
			 * and around every call the shim makes. */
			inst->memowner_obj = owner_obj;
			inst->mem_shared = 1;

			/* Into the owner's share ring, so ResizeMemory can
			 * re-point every peer when realloc moves the region.
			 * See memShareRing in m3_env.h. */
			inst->rt->memShareRing =
				owner->rt->memShareRing != NULL ?
				owner->rt->memShareRing : owner->rt;
			owner->rt->memShareRing = inst->rt;

			JS_DefinePropertyValueStr(ctx, inst_obj,
						  "__nsk_wasm_memowner",
						  JS_DupValue(ctx, owner_obj),
						  0);
			JS_FreeValue(ctx, memv);
			goto memory_done;
		}
		if (mem->pages < inst->mod->memoryInfo.initPages) {
			JS_FreeValue(ctx, memv);
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError",
				"imported memory is smaller than the module's "
				"declared minimum");
		}

		/* Hand the page's own region to the runtime. Its ArrayBuffer
		 * keeps pointing at the same bytes, so views the page built
		 * before instantiation stay live. */
		inst->rt->memory.mallocated = mem->hdr;
		inst->rt->memory.numPages = mem->pages;
		inst->rt->memory.maxPages = mem->max_pages ? mem->max_pages :
			(inst->mod->memoryInfo.maxPages ?
			 inst->mod->memoryInfo.maxPages : 65536);
		mem->hdr->length = (size_t)mem->pages * NSW_PAGE_SIZE;
		mem->hdr->runtime = inst->rt;
		mem->hdr->maxStack = (m3slot_t *)inst->rt->stack +
				     inst->rt->numStackSlots;

		mem->inst = inst;
		mem->owns_region = 0;	/* the runtime frees it now */
		JS_DefinePropertyValueStr(ctx, memv, "__nsk_wasm_instance",
					  JS_DupValue(ctx, inst_obj), 0);

		/* Share one cached ArrayBuffer between the Memory object and
		 * the instance, so a grow detaches exactly the buffer the
		 * page is holding. */
		if (!JS_IsUndefined(mem->buf)) {
			inst->membuf = JS_DupValue(ctx, mem->buf);
			inst->membuf_ptr = (uint8_t *)(mem->hdr + 1);
			inst->membuf_len = (uint32_t)mem->hdr->length;
			/* The runtime owns these bytes now, so a view that
			 * outlives the Memory object must still pin it. */
			JS_DefinePropertyValueStr(ctx, mem->buf,
						  "__nsk_wasm_owner",
						  JS_DupValue(ctx, inst_obj),
						  0);
		}
		JS_FreeValue(ctx, memv);
	}
memory_done:

	/* ---- imported table ----
	 *
	 * Also before m3_LoadModule: element segments are written during the
	 * load, and for an imported table they belong in the caller's array,
	 * not in one this module allocates for itself. */
	if (inst->mod->tableImported) {
		const char *mname = inst->mod->tableImport.moduleUtf8;
		const char *fname = inst->mod->tableImport.fieldUtf8;
		struct nsw_table *tab;
		JSValue modv, tabv;

		if (!JS_IsObject(importObj)) {
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError",
				"module imports a table but no import object "
				"was given");
		}
		modv = JS_GetPropertyStr(ctx, importObj,
					 mname ? mname : "env");
		tabv = JS_IsObject(modv) ?
			JS_GetPropertyStr(ctx, modv,
				fname ? fname : "__indirect_function_table") :
			JS_UNDEFINED;
		JS_FreeValue(ctx, modv);

		tab = JS_GetOpaque(tabv, nsw_table_class_id);
		if (tab == NULL) {
			JS_FreeValue(ctx, tabv);
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError",
				"imported table is not a WebAssembly.Table");
		}
		if (tab->size < inst->mod->tableImportInitial) {
			JS_FreeValue(ctx, tabv);
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError",
				"imported table is smaller than the module's "
				"declared minimum");
		}
		if (nsw_table_bind_module(tab, inst->mod, inst_obj) != 0) {
			JS_FreeValue(ctx, tabv);
			JS_FreeValue(ctx, inst_obj);
			return JS_ThrowOutOfMemory(ctx);
		}
		inst->table = tab;
		/* The binding borrows inst_obj, so the instance has to keep
		 * the Table object alive for as long as it dispatches
		 * through it. */
		JS_DefinePropertyValueStr(ctx, inst_obj, "__nsk_wasm_table",
					  tabv, 0);
	}

	res = m3_LoadModule(inst->rt, inst->mod);
	if (res != NULL) {
		JS_FreeValue(ctx, inst_obj);
		return nsw_throw_named(ctx, "LinkError", res);
	}
	inst->loaded = 1;
	{
		extern void nsk_log(const char *);
		char b[160];

		snprintf(b, sizeof(b),
			 "WASMMEM init %u pages (max=%u) %s%s funcs=%u\n",
			 (unsigned)inst->rt->memory.numPages,
			 (unsigned)inst->rt->memory.maxPages,
			 inst->mod->memoryImported ? "imported" : "own",
			 inst->mem_shared ? "+shared" : "",
			 (unsigned)inst->mod->numFunctions);
		nsk_log(b);
	}

	/* That load ran the element segments. If they landed in a table we
	 * imported, the table now holds pointers into this module. */
	if (inst->table != NULL && inst->mod->numElementSegments > 0 &&
	    nsw_table_note_elements(ctx, inst->table, inst->mod,
				    inst_obj) != 0) {
		JS_FreeValue(ctx, inst_obj);
		return JS_ThrowOutOfMemory(ctx);
	}

	/* ---- link function imports ---- */
	if (inst->mod->numFuncImports > 0) {
		if (!JS_IsObject(importObj)) {
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError",
					       "module has imports but no "
					       "import object was given");
		}
		inst->tramps = calloc(inst->mod->numFuncImports,
				      sizeof(*inst->tramps));
		if (inst->tramps == NULL) {
			JS_FreeValue(ctx, inst_obj);
			return JS_ThrowOutOfMemory(ctx);
		}
	}
	for (i = 0; i < inst->mod->numFuncImports; i++) {
		M3Function *f = &inst->mod->functions[i];
		const char *mname = f->import.moduleUtf8;
		const char *fname = f->import.fieldUtf8;
		JSValue modv, fnv;
		struct nsw_tramp *t;
		char sigbuf[64];
		char *sig = sigbuf;
		size_t signeed = (size_t)f->funcType->numRets +
				 f->funcType->numArgs + 4;

		modv = JS_GetPropertyStr(ctx, importObj, mname);
		if (!JS_IsObject(modv)) {
			JS_FreeValue(ctx, modv);
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError", mname);
		}
		fnv = JS_GetPropertyStr(ctx, modv, fname);
		JS_FreeValue(ctx, modv);
		if (!JS_IsFunction(ctx, fnv)) {
			JS_FreeValue(ctx, fnv);
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError", fname);
		}

		t = malloc(sizeof(*t));
		if (t == NULL) {
			JS_FreeValue(ctx, fnv);
			JS_FreeValue(ctx, inst_obj);
			return JS_ThrowOutOfMemory(ctx);
		}
		t->inst = inst;
		t->fn = fnv;	/* ref moves into the trampoline */
		inst->tramps[inst->ntramps++] = t;

		/* An import with many params (or, with multi-value, many
		 * results) outgrows the stack buffer; wasm3 allows up to
		 * d_m3MaxSaneFunctionArgRetCount of each. */
		if (signeed > sizeof(sigbuf)) {
			sig = malloc(signeed);
			if (sig == NULL) {
				JS_FreeValue(ctx, inst_obj);
				return JS_ThrowOutOfMemory(ctx);
			}
		}
		if (nsw_signature(f->funcType, sig, signeed)) {
			if (sig != sigbuf)
				free(sig);
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError",
					       "unrepresentable import type");
		}
		res = m3_LinkRawFunctionEx(inst->mod, mname, fname, sig,
					   nsw_rawcall, t);
		if (sig != sigbuf)
			free(sig);
		if (res != NULL && res != m3Err_functionLookupFailed) {
			JS_FreeValue(ctx, inst_obj);
			return nsw_throw_named(ctx, "LinkError", res);
		}
	}

	/* Compile everything up front: exports are called through raw
	 * IM3Function pointers (not m3_FindFunction, which is what normally
	 * triggers the lazy compile), and this also surfaces bad code as a
	 * CompileError at instantiation rather than mid-run. */
	res = m3_CompileModule(inst->mod);
	if (res != NULL) {
		JS_FreeValue(ctx, inst_obj);
		return nsw_throw_named(ctx, "CompileError", res);
	}

	{
		M3MemoryHeader *shdr = inst->rt->memory.mallocated;
		IM3Runtime start_rt = NULL;
		void *start_stack = NULL;

		if (shdr != NULL) {
			start_rt = shdr->runtime;
			start_stack = shdr->maxStack;
			shdr->runtime = inst->rt;
			shdr->maxStack = (m3slot_t *)inst->rt->stack +
					 inst->rt->numStackSlots;
		}
		res = m3_RunStart(inst->mod);
		if (shdr != NULL) {
			/* The start function may have grown memory, which
			 * reallocs the header: restore onto the current one. */
			M3MemoryHeader *now = inst->rt->memory.mallocated;

			if (now != NULL) {
				now->runtime = start_rt;
				now->maxStack = start_stack;
			}
		}
	}
	if (res != NULL) {
		if (inst->has_pending) {
			JSValue exc = inst->pending_exc;

			inst->pending_exc = JS_UNDEFINED;
			inst->has_pending = 0;
			JS_FreeValue(ctx, inst_obj);
			return JS_Throw(ctx, exc);
		}
		JS_FreeValue(ctx, inst_obj);
		return nsw_throw_named(ctx, "RuntimeError", res);
	}

	/* ---- exports object ---- */
	exports = JS_NewObject(ctx);
	for (i = inst->mod->numFuncImports; i < inst->mod->numFunctions; i++) {
		M3Function *f = &inst->mod->functions[i];
		uint16_t n;

		for (n = 0; n < f->numNames; n++) {
			JSValue fn;

			if (f->names[n] == NULL)
				continue;
			fn = nsw_make_export_fn(ctx, inst_obj, inst, i);
			if (JS_IsException(fn)) {
				JS_FreeValue(ctx, JS_GetException(ctx));
				continue;
			}
			JS_DefinePropertyValueStr(ctx, exports, f->names[n],
						  fn, JS_PROP_ENUMERABLE);
		}
	}
	/* Memory and table go on the exports object under the names the
	 * module chose -- Emscripten minifies them (its glue does
	 * `wasmExports["Vh"]`), so a conventional name would simply not be
	 * found. An imported memory is not an export at all, and the page
	 * already holds that object, so it is skipped.
	 *
	 * `__indirect_function_table` is kept as an alias when the module
	 * exported a table under some other name: unminified Emscripten
	 * builds and hand-written wasm use it, and it costs one property. */
	if (!inst->mod->memoryImported &&
	    inst->mod->memoryExportName != NULL) {
		uint32_t msize = 0;

		if (nsw_runtime_mem(inst->rt, &msize) != NULL) {
			JSValue mem = nsw_memory_bind(ctx, inst_obj, inst);

			if (!JS_IsException(mem))
				JS_DefinePropertyValueStr(ctx, exports,
					inst->mod->memoryExportName, mem,
					JS_PROP_ENUMERABLE);
			else
				JS_FreeValue(ctx, JS_GetException(ctx));
		}
	}
	if (inst->mod->table0Size > 0 && !inst->mod->tableImported &&
	    inst->mod->tableExportName != NULL) {
		JSValue tab = nsw_table_bind(ctx, inst_obj, inst);

		if (!JS_IsException(tab)) {
			JS_DefinePropertyValueStr(ctx, exports,
				inst->mod->tableExportName,
				JS_DupValue(ctx, tab), JS_PROP_ENUMERABLE);
			if (strcmp(inst->mod->tableExportName,
				   "__indirect_function_table") != 0)
				JS_DefinePropertyValueStr(ctx, exports,
					"__indirect_function_table", tab,
					JS_PROP_ENUMERABLE);
			else
				JS_FreeValue(ctx, tab);
		} else {
			JS_FreeValue(ctx, JS_GetException(ctx));
		}
	}

	JS_DefinePropertyValueStr(ctx, inst_obj, "exports", exports,
				  JS_PROP_ENUMERABLE);
	return inst_obj;
}

static JSValue nsw_instance_ctor(JSContext *ctx, JSValueConst new_target,
				 int argc, JSValueConst *argv)
{
	struct nsw_module *m;

	(void)new_target;
	if (argc < 1 ||
	    (m = JS_GetOpaque(argv[0], nsw_module_class_id)) == NULL)
		return JS_ThrowTypeError(ctx,
			"WebAssembly.Instance needs a WebAssembly.Module");
	return nsw_instantiate(ctx, m->bytes, m->len,
			       argc >= 2 ? argv[1] : JS_UNDEFINED);
}

/* ------------------------------------------------------------------ */
/* namespace functions                                                */
/* ------------------------------------------------------------------ */

static JSValue nsw_promise_of(JSContext *ctx, JSValue value_or_exc)
{
	JSValue resolving[2], promise, ret;
	int is_exc = JS_IsException(value_or_exc);
	JSValue arg;

	promise = JS_NewPromiseCapability(ctx, resolving);
	if (JS_IsException(promise)) {
		JS_FreeValue(ctx, value_or_exc);
		return promise;
	}
	if (is_exc)
		arg = JS_GetException(ctx);
	else
		arg = value_or_exc;
	ret = JS_Call(ctx, resolving[is_exc ? 1 : 0], JS_UNDEFINED, 1, &arg);
	JS_FreeValue(ctx, ret);
	JS_FreeValue(ctx, arg);
	JS_FreeValue(ctx, resolving[0]);
	JS_FreeValue(ctx, resolving[1]);
	return promise;
}

static JSValue nsw_wa_validate(JSContext *ctx, JSValueConst this_val,
			       int argc, JSValueConst *argv)
{
	uint8_t *bytes;
	size_t len;

	(void)this_val;
	if (argc < 1 ||
	    (bytes = nsw_get_bytes(ctx, argv[0], &len)) == NULL)
		return JS_EXCEPTION;
	return JS_NewBool(ctx, nsw_validate_bytes(bytes, len) == NULL);
}

static JSValue nsw_wa_compile(JSContext *ctx, JSValueConst this_val,
			      int argc, JSValueConst *argv)
{
	uint8_t *bytes;
	size_t len;

	(void)this_val;
	if (argc < 1 ||
	    (bytes = nsw_get_bytes(ctx, argv[0], &len)) == NULL)
		return nsw_promise_of(ctx, JS_EXCEPTION);
	return nsw_promise_of(ctx, nsw_module_from_bytes(ctx, bytes, len));
}

static JSValue nsw_wa_instantiate(JSContext *ctx, JSValueConst this_val,
				  int argc, JSValueConst *argv)
{
	JSValueConst importObj = argc >= 2 ? argv[1] : JS_UNDEFINED;
	struct nsw_module *m;

	(void)this_val;
	if (argc < 1)
		return nsw_promise_of(ctx, JS_ThrowTypeError(ctx,
			"WebAssembly.instantiate needs an argument"));

	m = JS_GetOpaque(argv[0], nsw_module_class_id);
	if (m != NULL) {
		/* (module, imports) -> Promise<Instance> */
		return nsw_promise_of(ctx,
			nsw_instantiate(ctx, m->bytes, m->len, importObj));
	}

	/* (bytes, imports) -> Promise<{module, instance}> */
	{
		uint8_t *bytes;
		size_t len;
		JSValue module_obj, inst_obj, pair;

		bytes = nsw_get_bytes(ctx, argv[0], &len);
		if (bytes == NULL)
			return nsw_promise_of(ctx, JS_EXCEPTION);

		module_obj = nsw_module_from_bytes(ctx, bytes, len);
		if (JS_IsException(module_obj))
			return nsw_promise_of(ctx, module_obj);

		/* the Module copy survives; instantiate from it so the
		 * caller's buffer can be collected */
		m = JS_GetOpaque(module_obj, nsw_module_class_id);
		inst_obj = nsw_instantiate(ctx, m->bytes, m->len, importObj);
		if (JS_IsException(inst_obj)) {
			JS_FreeValue(ctx, module_obj);
			return nsw_promise_of(ctx, inst_obj);
		}
		pair = JS_NewObject(ctx);
		JS_DefinePropertyValueStr(ctx, pair, "module", module_obj,
					  JS_PROP_ENUMERABLE);
		JS_DefinePropertyValueStr(ctx, pair, "instance", inst_obj,
					  JS_PROP_ENUMERABLE);
		return nsw_promise_of(ctx, pair);
	}
}

/* ------------------------------------------------------------------ */
/* install                                                            */
/* ------------------------------------------------------------------ */

static const JSCFunctionListEntry nsw_memory_proto_funcs[] = {
	JS_CGETSET_DEF("buffer", nsw_memory_get_buffer, NULL),
	JS_CFUNC_DEF("grow", 1, nsw_memory_grow),
};

static const JSCFunctionListEntry nsw_table_proto_funcs[] = {
	JS_CGETSET_DEF("length", nsw_table_get_length, NULL),
	JS_CFUNC_DEF("get", 1, nsw_table_get),
	JS_CFUNC_DEF("set", 2, nsw_table_set),
	JS_CFUNC_DEF("grow", 1, nsw_table_grow),
};

static const JSCFunctionListEntry nsw_global_proto_funcs[] = {
	JS_CGETSET_DEF("value", nsw_global_get_value, nsw_global_set_value),
};

static const JSCFunctionListEntry nsw_wa_funcs[] = {
	JS_CFUNC_DEF("validate", 1, nsw_wa_validate),
	JS_CFUNC_DEF("compile", 1, nsw_wa_compile),
	JS_CFUNC_DEF("instantiate", 2, nsw_wa_instantiate),
};

static void nsw_define_class(JSContext *ctx, JSValueConst wa,
			     const char *name, JSClassID class_id,
			     JSCFunction *ctor_fn, int ctor_len,
			     const JSCFunctionListEntry *proto_funcs,
			     int nproto_funcs)
{
	JSValue proto, ctor;

	proto = JS_NewObject(ctx);
	if (proto_funcs != NULL)
		JS_SetPropertyFunctionList(ctx, proto, proto_funcs,
					   nproto_funcs);
	JS_SetClassProto(ctx, class_id, JS_DupValue(ctx, proto));

	ctor = JS_NewCFunction2(ctx, ctor_fn, name, ctor_len,
				JS_CFUNC_constructor, 0);
	JS_SetConstructor(ctx, ctor, proto);
	JS_FreeValue(ctx, proto);
	JS_DefinePropertyValueStr(ctx, wa, name, ctor,
				  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

void nsk_wasm_install(JSContext *ctx)
{
	JSRuntime *rt = JS_GetRuntime(ctx);
	JSValue global, wa;

	JS_NewClassID(rt, &nsw_module_class_id);
	JS_NewClassID(rt, &nsw_instance_class_id);
	JS_NewClassID(rt, &nsw_memory_class_id);
	JS_NewClassID(rt, &nsw_table_class_id);
	JS_NewClassID(rt, &nsw_global_class_id);
	if (!JS_IsRegisteredClass(rt, nsw_module_class_id)) {
		JS_NewClass(rt, nsw_module_class_id, &nsw_module_class);
		JS_NewClass(rt, nsw_instance_class_id, &nsw_instance_class);
		JS_NewClass(rt, nsw_memory_class_id, &nsw_memory_class);
		JS_NewClass(rt, nsw_table_class_id, &nsw_table_class);
		JS_NewClass(rt, nsw_global_class_id, &nsw_global_class);
	}

	global = JS_GetGlobalObject(ctx);

	wa = JS_NewObject(ctx);
	JS_SetPropertyFunctionList(ctx, wa, nsw_wa_funcs,
			(int)(sizeof(nsw_wa_funcs) / sizeof(nsw_wa_funcs[0])));

	nsw_define_class(ctx, wa, "Module", nsw_module_class_id,
			 nsw_module_ctor, 1, NULL, 0);
	nsw_define_class(ctx, wa, "Instance", nsw_instance_class_id,
			 nsw_instance_ctor, 2, NULL, 0);
	nsw_define_class(ctx, wa, "Memory", nsw_memory_class_id,
			 nsw_memory_ctor, 1, nsw_memory_proto_funcs,
			 (int)(sizeof(nsw_memory_proto_funcs) /
			       sizeof(nsw_memory_proto_funcs[0])));
	nsw_define_class(ctx, wa, "Table", nsw_table_class_id,
			 (JSCFunction *)nsw_table_ctor, 1,
			 nsw_table_proto_funcs,
			 (int)(sizeof(nsw_table_proto_funcs) /
			       sizeof(nsw_table_proto_funcs[0])));
	nsw_define_class(ctx, wa, "Global", nsw_global_class_id,
			 nsw_global_ctor, 2, nsw_global_proto_funcs,
			 (int)(sizeof(nsw_global_proto_funcs) /
			       sizeof(nsw_global_proto_funcs[0])));

	JS_DefinePropertyValueStr(ctx, global, "WebAssembly", wa,
				  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
	JS_FreeValue(ctx, global);

	/* Error hierarchy + streaming wrappers; a JS one-liner beats hand-
	 * building subclasses of Error through the C API. */
	{
		static const char src[] =
		"(function(WA){"
		"WA.CompileError=class CompileError extends Error{};"
		"WA.LinkError=class LinkError extends Error{};"
		"WA.RuntimeError=class RuntimeError extends Error{};"
		"WA.compileStreaming=function(src){"
		 "return Promise.resolve(src).then(function(r){"
		  "return r&&typeof r.arrayBuffer==='function'?"
		   "r.arrayBuffer():r;})"
		  ".then(function(b){return WA.compile(b);});};"
		"WA.instantiateStreaming=function(src,imp){"
		 "return Promise.resolve(src).then(function(r){"
		  "return r&&typeof r.arrayBuffer==='function'?"
		   "r.arrayBuffer():r;})"
		  ".then(function(b){return WA.instantiate(b,imp);});};"
		"})(globalThis.WebAssembly);";
		JSValue r = JS_Eval(ctx, src, sizeof(src) - 1,
				    "<wasm-install>", JS_EVAL_TYPE_GLOBAL);

		if (JS_IsException(r))
			JS_FreeValue(ctx, JS_GetException(ctx));
		JS_FreeValue(ctx, r);
	}
}
