/*
 * Copyright 2026 NetSurf ColibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * Native QuickJS core: classes, realms, wrappers, strings, errors.
 *
 * One JSRuntime per window heap, one JSContext per document. Every realm
 * builds its own prototypes and interface objects from the generated class
 * table, so nothing a page does to a prototype can reach another page.
 */

#include <assert.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <strings.h>

#include "utils/log.h"
#include "utils/corestrings.h"
#include "utils/utils.h"

#include "javascript/quickjs/qjs_internal.h"

JSClassID nsq_xclass_id[NSQ_XCLASS__END - NSQ_CLASS__COUNT];

/* ---- class table ---- */

int nsq_class_parent(int klass)
{
	if (klass == NSQ_XCLASS_SVG_ELEMENT) {
		return NSQ_CLASS_ELEMENT;
	}
	if (klass < 0 || klass >= NSQ_CLASS__COUNT) {
		return NSQ_CLASS_NONE;
	}
	return nsq_classes[klass].parent;
}

JSClassID nsq_any_class_id(int klass)
{
	if (klass >= NSQ_CLASS__COUNT) {
		return nsq_xclass_id[klass - NSQ_CLASS__COUNT];
	}
	return nsq_class_id[klass];
}

static const char *nsq_class_name(int klass)
{
	if (klass == NSQ_XCLASS_SVG_ELEMENT) {
		return "SVGElement";
	}
	if (klass == NSQ_XCLASS_WINDOW_PROPERTIES) {
		return "WindowProperties";
	}
	if (klass == NSQ_XCLASS_DOCUMENT_NAMED) {
		return "DocumentNamedProperties";
	}
	return nsq_classes[klass].name;
}

/** class index from a JSClassID; -1 if not ours. Ids are dense from the
 * first one allocated, in table order. */
static int nsq_class_of_id(JSClassID id)
{
	JSClassID first = nsq_class_id[0];

	if (id < first || id >= first + NSQ_ALL_CLASSES) {
		return -1;
	}
	return (int)(id - first);
}

/* SVG elements are Elements with their own prototype; the private data is
 * Element's. */
static void nsq_svg_finalizer(JSRuntime *rt, JSValueConst val)
{
	element_private_t *priv =
		JS_GetOpaque(val, nsq_xclass_id[NSQ_XCLASS_SVG_ELEMENT -
						NSQ_CLASS__COUNT]);
	if (priv == NULL) {
		return;
	}
	nsq_element___fini(rt, priv);
	free(priv);
}

/* exported interface documented in qjs.h */
JSValue nsq_dataset(JSContext *ctx, JSValue *slot, struct dom_node *node)
{
	if (!JS_IsObject(*slot)) {
		JSValue m = nsq_dom_string_map___new(ctx, node);

		if (JS_IsException(m)) {
			return m;
		}
		*slot = m;
	}
	return JS_DupValue(ctx, *slot);
}

/* SVGElement.prototype.dataset: HTMLOrSVGElement gives SVG elements the same
 * map, over the same Element slot HTMLElement's getter uses. */
static JSValue nsq_svg_dataset(JSContext *ctx, JSValueConst this_val,
			       int argc, JSValueConst *argv)
{
	element_private_t *priv =
		JS_GetOpaque(this_val, nsq_xclass_id[NSQ_XCLASS_SVG_ELEMENT -
						     NSQ_CLASS__COUNT]);

	(void) argc;
	(void) argv;
	if (priv == NULL) {
		return JS_ThrowTypeError(ctx, "Illegal invocation");
	}
	return nsq_dataset(ctx, &priv->dataset, priv->parent.node);
}

static void nsq_svg_gc_mark(JSRuntime *rt, JSValueConst val,
			    JS_MarkFunc *mark_func)
{
	element_private_t *priv =
		JS_GetOpaque(val, nsq_xclass_id[NSQ_XCLASS_SVG_ELEMENT -
						NSQ_CLASS__COUNT]);
	if (priv != NULL) {
		nsq_element___mark(rt, priv, mark_func);
	}
}

/**
 * Register every class with a runtime.
 *
 * The ids are global (generated code indexes nsq_class_id[]), so they are
 * allocated once, consecutively, by the first runtime, and every later
 * runtime registers the same ids and moves its own allocator past them.
 */
static bool nsq_register_classes(JSRuntime *rt)
{
	int k;
	JSClassID max_id = 0;

	for (k = 0; k < NSQ_ALL_CLASSES; k++) {
		JSClassID *idp = (k < NSQ_CLASS__COUNT)
			? &nsq_class_id[k]
			: &nsq_xclass_id[k - NSQ_CLASS__COUNT];
		JSClassDef def;

		JS_NewClassID(rt, idp);
		if (k > 0 && *idp != nsq_class_id[0] + (JSClassID)k) {
			NSLOG(netsurf, CRITICAL, "class ids not dense at %d", k);
			return false;
		}
		if (*idp > max_id) {
			max_id = *idp;
		}

		memset(&def, 0, sizeof(def));
		def.class_name = nsq_class_name(k);
		if (k == NSQ_XCLASS_SVG_ELEMENT) {
			def.finalizer = nsq_svg_finalizer;
			def.gc_mark = nsq_svg_gc_mark;
		} else if (k >= NSQ_CLASS__COUNT) {
			def.finalizer = nsq_named_finalizer;
		} else if (!nsq_classes[k].global) {
			def.finalizer = nsq_classes[k].finalizer;
			def.gc_mark = nsq_classes[k].gc_mark;
		}
		def.exotic = (JSClassExoticMethods *)(k >= NSQ_CLASS__COUNT &&
				k != NSQ_XCLASS_SVG_ELEMENT ?
				nsq_named_exotic(k) : nsq_class_exotic(k));
		if (JS_NewClass(rt, *idp, &def) != 0) {
			return false;
		}
	}

	/* a fresh runtime's allocator starts low: step it past ours */
	for (;;) {
		JSClassID t = 0;
		if (JS_NewClassID(rt, &t) > max_id) {
			break;
		}
	}
	return true;
}

/* ---- unwrapping ---- */

static bool nsq_class_is_a(int k, int want)
{
	while (k != NSQ_CLASS_NONE) {
		if (k == want) {
			return true;
		}
		k = nsq_class_parent(k);
	}
	return false;
}

/* Realm globals. QuickJS makes the global object itself, so it carries no
 * private data of ours: a Window (or EventTarget) method called on `window`
 * finds its Window here. Main thread only; a handful of entries. */
struct nsq_global_ent {
	void *obj;
	window_private_t *win;
};
static struct nsq_global_ent *nsq_globals;
static size_t nsq_nglobals, nsq_aglobals;

void nsq_global_register(JSValueConst g, window_private_t *win)
{
	if (nsq_nglobals == nsq_aglobals) {
		size_t n = nsq_aglobals ? nsq_aglobals * 2 : 8;
		struct nsq_global_ent *t =
			realloc(nsq_globals, n * sizeof(*t));

		if (t == NULL) {
			return;
		}
		nsq_globals = t;
		nsq_aglobals = n;
	}
	nsq_globals[nsq_nglobals].obj = JS_VALUE_GET_PTR(g);
	nsq_globals[nsq_nglobals].win = win;
	nsq_nglobals++;
}

void nsq_global_forget(window_private_t *win)
{
	size_t i;

	for (i = 0; i < nsq_nglobals; i++) {
		if (nsq_globals[i].win == win) {
			nsq_globals[i] = nsq_globals[--nsq_nglobals];
			return;
		}
	}
}

static window_private_t *nsq_global_win(JSValueConst v)
{
	void *p = JS_VALUE_GET_PTR(v);
	size_t i;

	for (i = 0; i < nsq_nglobals; i++) {
		if (nsq_globals[i].obj == p) {
			return nsq_globals[i].win;
		}
	}
	return NULL;
}

void *nsq_unwrap(JSValueConst v, int klass)
{
	JSClassID id = JS_GetClassID(v);
	int k;

	if (id == JS_INVALID_CLASS_ID) {
		return NULL;
	}
	k = nsq_class_of_id(id);
	if (k < 0) {
		/* not a wrapper: perhaps a realm's global, i.e. a Window */
		if (JS_IsObject(v) && nsq_class_is_a(NSQ_CLASS_WINDOW, klass)) {
			return nsq_global_win(v);
		}
		return NULL;
	}
	if (!nsq_class_is_a(k, klass)) {
		return NULL;
	}
	return JS_GetOpaque(v, id);
}

bool nsq_is(JSValueConst v, int klass)
{
	return nsq_unwrap(v, klass) != NULL;
}

void *nsq_this(JSContext *ctx, JSValueConst this_val, int klass)
{
	/* a bare call of a Window member (`addEventListener(...)`) has no
	 * receiver: it means this realm's window */
	if (!JS_IsObject(this_val) &&
	    nsq_class_is_a(NSQ_CLASS_WINDOW, klass)) {
		return nsq_global_this(ctx, this_val);
	}
	return nsq_unwrap(this_val, klass);
}

void *nsq_global_this(JSContext *ctx, JSValueConst this_val)
{
	jsthread *t = nsq_thread(ctx);
	jsthread *o;

	if (t == NULL) {
		return NULL;
	}
	if (!JS_IsObject(this_val)) {
		/* a bare call: this realm's window */
		return t->win;
	}
	/* the receiver may be another realm's global on this runtime */
	for (o = t->heap->threads; o != NULL; o = o->next) {
		JSValue g;
		bool same;

		if (o->ctx == NULL || o->win == NULL) {
			continue;
		}
		g = JS_GetGlobalObject(o->ctx);
		same = JS_VALUE_GET_PTR(g) == JS_VALUE_GET_PTR(this_val);
		JS_FreeValue(o->ctx, g);
		if (same) {
			return o->win;
		}
	}
	return NULL;
}

JSValue nsq_proto(JSContext *ctx, int klass)
{
	return JS_GetClassProto(ctx, nsq_any_class_id(klass));
}

JSValue nsq_new_from_target(JSContext *ctx, JSValueConst new_target, int klass)
{
	JSValue proto, obj;

	proto = JS_GetPropertyStr(ctx, new_target, "prototype");
	if (JS_IsException(proto)) {
		return proto;
	}
	if (!JS_IsObject(proto)) {
		JS_FreeValue(ctx, proto);
		proto = nsq_proto(ctx, klass);
	}
	obj = JS_NewObjectProtoClass(ctx, proto, nsq_any_class_id(klass));
	JS_FreeValue(ctx, proto);
	return obj;
}

/* ---- errors ---- */

JSValue nsq_throw_illegal_invocation(JSContext *ctx)
{
	return JS_ThrowTypeError(ctx, "Illegal invocation");
}

JSValue nsq_throw_argc(JSContext *ctx, const char *iface, const char *op,
		       int need, int have)
{
	return JS_ThrowTypeError(ctx,
		"Failed to execute '%s' on '%s': %d argument%s required, but only %d present.",
		op, iface, need, need == 1 ? "" : "s", have);
}

/* legacy DOMException names, by code */
static const char *const nsq_dom_exception_names[] = {
	NULL,
	"IndexSizeError", "DOMStringSizeError", "HierarchyRequestError",
	"WrongDocumentError", "InvalidCharacterError", "NoDataAllowedError",
	"NoModificationAllowedError", "NotFoundError", "NotSupportedError",
	"InUseAttributeError", "InvalidStateError", "SyntaxError",
	"InvalidModificationError", "NamespaceError", "InvalidAccessError",
	"ValidationError", "TypeMismatchError", "SecurityError",
	"NetworkError", "AbortError", "URLMismatchError",
	"QuotaExceededError", "TimeoutError", "InvalidNodeTypeError",
	"DataCloneError",
};

JSValue nsq_throw_dom_named(JSContext *ctx, const char *name, const char *msg)
{
	jsthread *t = nsq_thread(ctx);
	JSValue args[2], exc;

	if (t != NULL && JS_IsFunction(ctx, t->dom_exception)) {
		args[0] = JS_NewString(ctx, msg != NULL ? msg : "");
		args[1] = JS_NewString(ctx, name);
		exc = JS_CallConstructor(ctx, t->dom_exception, 2,
					 (JSValueConst *)args);
		JS_FreeValue(ctx, args[0]);
		JS_FreeValue(ctx, args[1]);
		if (JS_IsException(exc)) {
			return exc;
		}
		return JS_Throw(ctx, exc);
	}

	/* before polyfill.js has run: a plain Error carrying the name */
	exc = JS_NewError(ctx);
	JS_DefinePropertyValueStr(ctx, exc, "message",
				  JS_NewString(ctx, msg != NULL ? msg : ""),
				  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
	JS_DefinePropertyValueStr(ctx, exc, "name", JS_NewString(ctx, name),
				  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
	return JS_Throw(ctx, exc);
}

JSValue nsq_throw_dom(JSContext *ctx, dom_exception err, const char *what)
{
	unsigned int code = (unsigned int)err;
	const char *name = "Error";
	char msg[128];

	if (code < sizeof(nsq_dom_exception_names) /
		   sizeof(nsq_dom_exception_names[0]) &&
	    nsq_dom_exception_names[code] != NULL) {
		name = nsq_dom_exception_names[code];
	}
	snprintf(msg, sizeof(msg), "%s: %s", name,
		 what != NULL ? what : "DOM operation");
	return nsq_throw_dom_named(ctx, name, msg);
}

/* ---- settled promises ---- */

static JSValue nsq_promise_settle(JSContext *ctx, int which, JSValue v)
{
	JSValue funcs[2], p, r;

	p = JS_NewPromiseCapability(ctx, funcs);
	if (JS_IsException(p)) {
		JS_FreeValue(ctx, v);
		return p;
	}
	r = JS_Call(ctx, funcs[which], JS_UNDEFINED, 1, (JSValueConst *)&v);
	JS_FreeValue(ctx, r);
	JS_FreeValue(ctx, v);
	JS_FreeValue(ctx, funcs[0]);
	JS_FreeValue(ctx, funcs[1]);
	return p;
}

JSValue nsq_promise_resolved(JSContext *ctx, JSValue v)
{
	return nsq_promise_settle(ctx, 0, v);
}

JSValue nsq_promise_rejected_dom(JSContext *ctx, const char *name,
				 const char *msg)
{
	JSValue e;

	nsq_throw_dom_named(ctx, name, msg);
	e = JS_GetException(ctx);
	return nsq_promise_settle(ctx, 1, e);
}

/* ---- strings ---- */

JSValue nsq_dom_string(JSContext *ctx, dom_string *s)
{
	if (s == NULL) {
		return JS_NewStringLen(ctx, "", 0);
	}
	return JS_NewStringLen(ctx, dom_string_data(s),
			       dom_string_byte_length(s));
}

JSValue nsq_dom_string_or_null(JSContext *ctx, dom_string *s)
{
	if (s == NULL) {
		return JS_NULL;
	}
	return nsq_dom_string(ctx, s);
}

JSValue nsq_dom_string_take(JSContext *ctx, dom_string *s, bool nullable)
{
	JSValue v = nullable ? nsq_dom_string_or_null(ctx, s)
			     : nsq_dom_string(ctx, s);
	if (s != NULL) {
		dom_string_unref(s);
	}
	return v;
}

JSValue nsq_lwc_string(JSContext *ctx, lwc_string *s)
{
	if (s == NULL) {
		return JS_NewStringLen(ctx, "", 0);
	}
	return JS_NewStringLen(ctx, lwc_string_data(s), lwc_string_length(s));
}

int nsq_to_dom_string(JSContext *ctx, JSValueConst v, dom_string **out)
{
	size_t len;
	const char *s = JS_ToCStringLen(ctx, &len, v);
	dom_exception err;

	*out = NULL;
	if (s == NULL) {
		return -1;
	}
	err = dom_string_create((const uint8_t *)s, len, out);
	JS_FreeCString(ctx, s);
	if (err != DOM_NO_ERR) {
		JS_ThrowOutOfMemory(ctx);
		return -1;
	}
	return 0;
}

int nsq_to_dom_string_interned(JSContext *ctx, JSValueConst v,
			       dom_string **out)
{
	size_t len;
	const char *s = JS_ToCStringLen(ctx, &len, v);
	dom_exception err;

	*out = NULL;
	if (s == NULL) {
		return -1;
	}
	err = dom_string_create_interned((const uint8_t *)s, len, out);
	JS_FreeCString(ctx, s);
	if (err != DOM_NO_ERR) {
		JS_ThrowOutOfMemory(ctx);
		return -1;
	}
	return 0;
}

int nsq_to_dom_string_null_empty(JSContext *ctx, JSValueConst v,
				 dom_string **out)
{
	if (JS_IsNull(v)) {
		if (dom_string_create((const uint8_t *)"", 0, out) !=
		    DOM_NO_ERR) {
			JS_ThrowOutOfMemory(ctx);
			return -1;
		}
		return 0;
	}
	return nsq_to_dom_string(ctx, v, out);
}

int nsq_to_dom_string_nullable(JSContext *ctx, JSValueConst v,
			       dom_string **out)
{
	if (JS_IsNull(v) || JS_IsUndefined(v)) {
		*out = NULL;
		return 0;
	}
	return nsq_to_dom_string(ctx, v, out);
}

/* ---- bytes ---- */

uint8_t *nsq_bytes(JSContext *ctx, JSValueConst v, size_t *len)
{
	size_t off = 0, blen = 0, bpe = 0, total = 0;
	uint8_t *p;
	JSValue ab;

	*len = 0;
	if (!JS_IsObject(v)) {
		return NULL;
	}
	if (JS_IsArrayBuffer(v)) {
		return JS_GetArrayBuffer(ctx, len, v);
	}
	if (JS_GetTypedArrayType(v) >= 0) {
		ab = JS_GetTypedArrayBuffer(ctx, v, &off, &blen, &bpe);
	} else if (JS_IsDataView(v)) {
		uint32_t o = 0, l = 0;
		JSValue t;

		ab = JS_GetPropertyStr(ctx, v, "buffer");
		t = JS_GetPropertyStr(ctx, v, "byteOffset");
		JS_ToUint32(ctx, &o, t);
		JS_FreeValue(ctx, t);
		t = JS_GetPropertyStr(ctx, v, "byteLength");
		JS_ToUint32(ctx, &l, t);
		JS_FreeValue(ctx, t);
		off = o;
		blen = l;
	} else {
		return NULL;
	}
	if (JS_IsException(ab)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		return NULL;
	}
	p = JS_GetArrayBuffer(ctx, &total, ab);
	JS_FreeValue(ctx, ab);	/* v keeps it alive */
	if (p == NULL) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		return NULL;
	}
	if (off > total || blen > total - off) {
		return NULL;
	}
	*len = blen;
	return p + off;
}

/* ---- threads ---- */

jsthread *nsq_thread(JSContext *ctx)
{
	return JS_GetContextOpaque(ctx);
}

jsheap *nsq_heap(JSContext *ctx)
{
	return JS_GetRuntimeOpaque(JS_GetRuntime(ctx));
}

struct browser_window *nsq_owner_bw(JSContext *ctx)
{
	jsthread *t = nsq_thread(ctx);
	return t != NULL ? t->bw : NULL;
}

struct html_content *nsq_owner_doc(JSContext *ctx)
{
	jsthread *t = nsq_thread(ctx);
	return t != NULL ? t->htmlc : NULL;
}

JSContext *nsq_thread_ctx(jsthread *thread)
{
	return thread->ctx;
}

/* ---- pointer maps ---- */

static unsigned int nsq_ptr_hash(void *key)
{
	uintptr_t p = (uintptr_t)key;
	p ^= p >> 16;
	p *= 0x45d9f3bu;
	p ^= p >> 16;
	return (unsigned int)p;
}

static struct nsq_ptr_slot *nsq_ptrmap_find(struct nsq_ptrmap *m, void *key)
{
	unsigned int mask, i;

	if (m->slots == NULL) {
		return NULL;
	}
	mask = m->size - 1;
	for (i = nsq_ptr_hash(key) & mask; ; i = (i + 1) & mask) {
		struct nsq_ptr_slot *s = &m->slots[i];
		if (s->key == NULL) {
			return NULL;
		}
		if (s->key == key) {
			return s;
		}
	}
}

static bool nsq_ptrmap_grow(struct nsq_ptrmap *m)
{
	struct nsq_ptr_slot *old = m->slots;
	unsigned int oldsize = m->size, i, live = 0, size;
	struct nsq_ptr_slot *n;

	/* only live entries move, so tombstones die here and a map that
	 * churns is rehashed in place rather than grown */
	for (i = 0; i < oldsize; i++) {
		if (old[i].key != NULL && old[i].key != NSQ_PTR_TOMB) {
			live++;
		}
	}
	size = oldsize ? oldsize : 256;
	while ((live + 1) * 2 >= size) {
		size *= 2;
	}
	n = calloc(size, sizeof(*n));
	if (n == NULL) {
		return false;
	}
	m->slots = n;
	m->size = size;
	m->used = 0;
	for (i = 0; i < oldsize; i++) {
		if (old[i].key != NULL && old[i].key != NSQ_PTR_TOMB) {
			unsigned int mask = size - 1, j;
			for (j = nsq_ptr_hash(old[i].key) & mask;
			     n[j].key != NULL; j = (j + 1) & mask) {
			}
			n[j] = old[i];
			m->used++;
		}
	}
	free(old);
	return true;
}

JSValue nsq_ptrmap_get(JSContext *ctx, struct nsq_ptrmap *m, void *key)
{
	struct nsq_ptr_slot *s = nsq_ptrmap_find(m, key);
	return s != NULL ? JS_DupValue(ctx, s->obj) : JS_UNDEFINED;
}

bool nsq_ptrmap_put(JSContext *ctx, struct nsq_ptrmap *m, void *key,
		    JSValueConst obj)
{
	unsigned int mask, i;

	if ((m->used + 1) * 4 >= m->size * 3 && !nsq_ptrmap_grow(m)) {
		return false;
	}
	mask = m->size - 1;
	for (i = nsq_ptr_hash(key) & mask;
	     m->slots[i].key != NULL && m->slots[i].key != NSQ_PTR_TOMB;
	     i = (i + 1) & mask) {
	}
	if (m->slots[i].key == NULL) {
		m->used++;
	}
	m->slots[i].key = key;
	m->slots[i].obj = JS_DupValue(ctx, obj);
	return true;
}

void nsq_ptrmap_del(JSContext *ctx, struct nsq_ptrmap *m, void *key)
{
	struct nsq_ptr_slot *s = nsq_ptrmap_find(m, key);
	JSValue v;

	if (s == NULL) {
		return;
	}
	v = s->obj;
	s->key = NSQ_PTR_TOMB;
	s->obj = JS_UNDEFINED;
	JS_FreeValue(ctx, v);	/* may run finalizers: slot first */
}

void nsq_ptrmap_free(JSContext *ctx, struct nsq_ptrmap *m)
{
	struct nsq_ptr_slot *slots = m->slots;
	unsigned int size = m->size, i;

	m->slots = NULL;
	m->size = m->used = 0;
	for (i = 0; i < size; i++) {
		if (slots[i].key != NULL && slots[i].key != NSQ_PTR_TOMB) {
			JS_FreeValue(ctx, slots[i].obj);
		}
	}
	free(slots);
}

void nsq_node_forget(JSContext *ctx, struct dom_node *node)
{
	jsthread *t = nsq_thread(ctx);

	if (t != NULL) {
		nsq_ptrmap_del(ctx, &t->nodes, node);
	}
}

/* ---- node classes ---- */

static int nsq_html_class(dom_html_element_type type)
{
	switch (type) {
#define C(T, K) case DOM_HTML_ELEMENT_TYPE_##T: return NSQ_CLASS_HTML_##K##_ELEMENT
	C(HTML, HTML); C(HEAD, HEAD); C(META, META); C(BASE, BASE);
	C(TITLE, TITLE); C(BODY, BODY); C(DIV, DIV); C(FORM, FORM);
	C(LINK, LINK); C(BUTTON, BUTTON); C(INPUT, INPUT);
	C(TEXTAREA, TEXT_AREA); C(OPTGROUP, OPT_GROUP); C(OPTION, OPTION);
	C(SELECT, SELECT); C(HR, HR); C(DL, DLIST); C(DIR, DIRECTORY);
	C(MENU, MENU); C(FIELDSET, FIELD_SET); C(LEGEND, LEGEND);
	C(P, PARAGRAPH);
	C(H1, HEADING); C(H2, HEADING); C(H3, HEADING);
	C(H4, HEADING); C(H5, HEADING); C(H6, HEADING);
	C(BLOCKQUOTE, QUOTE); C(Q, QUOTE); C(PRE, PRE); C(BR, BR);
	C(LABEL, LABEL); C(UL, ULIST); C(OL, OLIST); C(LI, LI);
	C(FONT, FONT); C(DEL, MOD); C(INS, MOD); C(A, ANCHOR);
	C(IMG, IMAGE); C(OBJECT, OBJECT); C(PARAM, PARAM);
	C(APPLET, APPLET); C(MAP, MAP); C(AREA, AREA); C(SCRIPT, SCRIPT);
	C(CAPTION, TABLE_CAPTION); C(TD, TABLE_CELL); C(TH, TABLE_CELL);
	C(COL, TABLE_COL); C(COLGROUP, TABLE_COL);
	C(THEAD, TABLE_SECTION); C(TBODY, TABLE_SECTION);
	C(TFOOT, TABLE_SECTION); C(TABLE, TABLE); C(TR, TABLE_ROW);
	C(STYLE, STYLE); C(FRAMESET, FRAME_SET); C(FRAME, FRAME);
	C(IFRAME, IFRAME); C(CANVAS, CANVAS); C(VIDEO, VIDEO);
	C(AUDIO, AUDIO); C(PROGRESS, PROGRESS); C(METER, METER);
	C(OUTPUT, OUTPUT); C(TEMPLATE, TEMPLATE); C(DETAILS, DETAILS);
	C(DIALOG, DIALOG); C(DATALIST, DATA_LIST); C(PICTURE, PICTURE);
	C(SOURCE, SOURCE); C(TRACK, TRACK); C(EMBED, EMBED);
#undef C
	case DOM_HTML_ELEMENT_TYPE__UNKNOWN:
	case DOM_HTML_ELEMENT_TYPE__COUNT:
		return NSQ_CLASS_HTML_UNKNOWN_ELEMENT;
	default:
		/* known, but without an interface of its own (basefont,
		 * isindex, span-likes) */
		return NSQ_CLASS_HTML_ELEMENT;
	}
}

static int nsq_element_class(struct dom_node *node)
{
	dom_string *ns = NULL;
	dom_html_element_type type;
	int k;

	if (dom_node_get_namespace(node, &ns) != DOM_NO_ERR || ns == NULL) {
		return NSQ_CLASS_ELEMENT;
	}
	if (!dom_string_isequal(ns, corestring_dom_html_namespace)) {
		bool svg = strcmp(dom_string_data(ns),
				  "http://www.w3.org/2000/svg") == 0;
		dom_string_unref(ns);
		return svg ? NSQ_XCLASS_SVG_ELEMENT : NSQ_CLASS_ELEMENT;
	}
	dom_string_unref(ns);

	if (dom_html_element_get_tag_type(node, &type) != DOM_NO_ERR) {
		type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	}
	k = nsq_html_class(type);

	/* An unknown tag that is a valid custom element name is HTMLElement
	 * (the upgrade later puts the defined class on top of that), and
	 * <slot> has no libdom tag type but an interface of its own. */
	if (type == DOM_HTML_ELEMENT_TYPE__UNKNOWN) {
		dom_string *tn = NULL;

		if (dom_node_get_node_name(node, &tn) == DOM_NO_ERR &&
		    tn != NULL) {
			const char *s = dom_string_data(tn);
			size_t n = dom_string_byte_length(tn);

			if (n > 2 && isalpha((unsigned char)s[0]) &&
			    memchr(s + 1, '-', n - 1) != NULL) {
				k = NSQ_CLASS_HTML_ELEMENT;
			} else if (n == 4 && strncasecmp(s, "slot", 4) == 0) {
				k = NSQ_CLASS_HTML_SLOT_ELEMENT;
			}
			dom_string_unref(tn);
		}
	}
	return k;
}

int nsq_node_class(struct dom_node *node)
{
	dom_node_type type;

	if (dom_node_get_node_type(node, &type) != DOM_NO_ERR) {
		return NSQ_CLASS_NODE;
	}
	switch (type) {
	case DOM_ELEMENT_NODE:
		return nsq_element_class(node);
	case DOM_TEXT_NODE:
		return NSQ_CLASS_TEXT;
	case DOM_COMMENT_NODE:
		return NSQ_CLASS_COMMENT;
	case DOM_DOCUMENT_NODE:
		return NSQ_CLASS_DOCUMENT;
	case DOM_DOCUMENT_TYPE_NODE:
		return NSQ_CLASS_DOCUMENT_TYPE;
	case DOM_DOCUMENT_FRAGMENT_NODE:
		return NSQ_CLASS_DOCUMENT_FRAGMENT;
	case DOM_ATTRIBUTE_NODE:
		return NSQ_CLASS_ATTR;
	default:
		return NSQ_CLASS_NODE;
	}
}

/** a new wrapper of class k for node; SVG elements use Element's init */
static JSValue nsq_node_new(JSContext *ctx, int k, struct dom_node *node)
{
	if (k == NSQ_XCLASS_SVG_ELEMENT) {
		JSValue obj = JS_NewObjectClass(ctx, nsq_any_class_id(k));
		element_private_t *priv;

		if (JS_IsException(obj)) {
			return obj;
		}
		priv = calloc(1, sizeof(*priv));
		if (priv == NULL) {
			JS_FreeValue(ctx, obj);
			return JS_ThrowOutOfMemory(ctx);
		}
		JS_SetOpaque(obj, priv);
		nsq_element___init(ctx, obj, priv, (struct dom_element *)node);
		return obj;
	}
	if (nsq_classes[k].new1 == NULL) {
		k = NSQ_CLASS_NODE;
	}
	return nsq_classes[k].new1(ctx, node);
}

struct dom_node *nsq_to_node(JSValueConst v)
{
	node_private_t *priv = nsq_unwrap(v, NSQ_CLASS_NODE);
	return priv != NULL ? priv->node : NULL;
}

/*
 * Is this pointer capable of being a live DOM node?
 *
 * A use-after-free hands us pointers into released chunks, and following
 * one loads a vtable out of the allocator's state (korrespondent.net). The
 * check cannot prove a node live, only that it cannot be: everything libdom
 * allocates sits above the image (___stacktop ends bss), dlmalloc clears
 * CINUSE in the header word of a freed block, and a live node's first word
 * points at one of libdom's static vtables inside the image (x.com,
 * 2026-08-26). The header test is proved against this allocator once before
 * it is trusted, or every node would read as dead.
 */
#ifdef _KOLIBRIOS
extern char __stacktop[];
#define NSQ_CHUNK_CINUSE 2

static bool nsq_heap_block_live(const void *p)
{
	size_t head = ((const size_t *)p)[-1];
	size_t size = head & ~(size_t)7;

	if ((head & NSQ_CHUNK_CINUSE) == 0) {
		return false;
	}
	return size >= 16 && size <= 0x01000000;
}

static int nsq_heap_check = -1;

static void nsq_heap_check_usable(void)
{
	void *probe = malloc(64);
	bool live_when_live, live_when_freed;

	if (probe == NULL) {
		nsq_heap_check = 0;
		return;
	}
	live_when_live = nsq_heap_block_live(probe);
	free(probe);
	/* deliberately reading the freed block's header */
	live_when_freed = nsq_heap_block_live(probe);
	nsq_heap_check = (live_when_live && !live_when_freed) ? 1 : 0;
	NSLOG(netsurf, INFO, "JSNODE heap check %s",
	      nsq_heap_check ? "enabled" : "DISABLED");
}

static bool nsq_node_plausible(struct dom_node *node)
{
	const char *why;
	uintptr_t vt = 0;
	char b[140];

	if (nsq_heap_check == -1) {
		nsq_heap_check_usable();
	}
	if ((uintptr_t)node < (uintptr_t)__stacktop) {
		why = "below heap";
	} else if (nsq_heap_check == 1 && !nsq_heap_block_live(node)) {
		why = "freed";
	} else {
		/* ___iend from our MENUET02 header, image base 0 */
		uintptr_t iend = *(volatile uintptr_t *)16;

		vt = *(uintptr_t *)node;
		if (vt < 0x1000 || vt >= iend || (vt & 3) != 0) {
			why = "bad vtable";
		} else {
			return true;
		}
	}
	snprintf(b, sizeof(b), "JSNODE bogus node %p (%s, word0=%08x) from %p\n",
		 (void *)node, why, (unsigned int)vt,
		 __builtin_return_address(1));
	nsk_log(b);
	return false;
}
#else
static bool nsq_node_plausible(struct dom_node *node)
{
	(void)node;
	return true;
}
#endif

JSValue nsq_node(JSContext *ctx, struct dom_node *node)
{
	jsthread *t = nsq_thread(ctx);
	JSValue obj;

	if (node == NULL || t == NULL || !nsq_node_plausible(node)) {
		return JS_NULL;
	}
	obj = nsq_ptrmap_get(ctx, &t->nodes, node);
	if (!JS_IsUndefined(obj)) {
		return obj;
	}
	obj = nsq_node_new(ctx, nsq_node_class(node), node);
	if (JS_IsException(obj)) {
		return obj;
	}
	if (!nsq_ptrmap_put(ctx, &t->nodes, node, obj)) {
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	return obj;
}

JSValue nsq_node_take(JSContext *ctx, struct dom_node *node)
{
	JSValue v = nsq_node(ctx, node);

	if (node != NULL) {
		dom_node_unref(node);
	}
	return v;
}

struct dom_node *nsq_arg_node(JSContext *ctx, JSValueConst v,
			      const char *iface, const char *op, int n)
{
	struct dom_node *node = nsq_to_node(v);

	if (node == NULL) {
		JS_ThrowTypeError(ctx, "Failed to execute '%s' on '%s': "
				  "parameter %d is not of type 'Node'.",
				  op, iface, n);
	}
	return node;
}

/* ---- realm setup ---- */

/** `new X()` for every interface object: the class's ctor, or WebIDL's
 * TypeError for one that is not constructible */
static JSValue nsq_interface_ctor(JSContext *ctx, JSValueConst new_target,
				  int argc, JSValueConst *argv, int magic)
{
	if (magic < NSQ_CLASS__COUNT && nsq_classes[magic].ctor != NULL) {
		return nsq_classes[magic].ctor(ctx, new_target, argc, argv);
	}
	return JS_ThrowTypeError(ctx,
				 "Failed to construct '%s': Illegal constructor",
				 nsq_class_name(magic));
}

/* Interfaces nsgenbind publishes but this build does not implement: their
 * interface objects stay off the global, so feature tests see the truth. */
static const char *const nsq_unimplemented[] = {
	"ApplicationCache", "AutocompleteErrorEvent", "BroadcastChannel",
	"CanvasProxy", "CloseEvent", "DOMElementMap", "DataTransfer",
	"DataTransferItem", "DataTransferItemList",
	"DedicatedWorkerGlobalScope", "DragEvent", "DrawingStyle",
	"EventSource", "External", "HTMLAllCollection",
	"HTMLDirectoryElement", "HTMLKeygenElement", "HTMLMenuItemElement",
	"ImageBitmap", "MediaController", "NodeFilter", "NodeIterator",
	"Path2D", "PseudoElement", "Range", "RelatedEvent", "SharedWorker",
	"SharedWorkerGlobalScope", "Touch", "TreeWalker", "URL",
	"URLSearchParams", "ValidityState", "Worker", "WorkerGlobalScope",
	"WorkerLocation", "WorkerNavigator",
};

static bool nsq_is_unimplemented(const char *name)
{
	size_t i;

	for (i = 0; i < sizeof(nsq_unimplemented) / sizeof(nsq_unimplemented[0]); i++) {
		if (strcmp(nsq_unimplemented[i], name) == 0) {
			return true;
		}
	}
	return false;
}

/**
 * One interface in one realm: its prototype (chained to the parent's in the
 * same realm), its interface object (chained to the parent's interface
 * object, as WebIDL has it), and the global property naming it.
 *
 * The primary global's prototype is not a class prototype -- nothing is
 * instantiated from it -- it becomes the global object's [[Prototype]].
 */
static bool nsq_realm_class(jsthread *t, JSValueConst global,
			    JSValueConst object_proto,
			    JSValueConst function_proto,
			    JSAtom to_string_tag, int k)
{
	JSContext *ctx = t->ctx;
	int parent = nsq_class_parent(k);
	const char *name = nsq_class_name(k);
	bool is_global = (k < NSQ_CLASS__COUNT) && nsq_classes[k].global;
	JSValue parent_proto, proto, ctor;

	/* the named properties objects are made by nsq_named_install(), one
	 * per realm, and have no interface object */
	if (k == NSQ_XCLASS_WINDOW_PROPERTIES ||
	    k == NSQ_XCLASS_DOCUMENT_NAMED) {
		return true;
	}

	parent_proto = (parent == NSQ_CLASS_NONE)
		? JS_DupValue(ctx, object_proto)
		: nsq_proto(ctx, parent);
	proto = JS_NewObjectProto(ctx, parent_proto);
	JS_FreeValue(ctx, parent_proto);
	if (JS_IsException(proto)) {
		return false;
	}

	if (k < NSQ_CLASS__COUNT) {
		JS_SetPropertyFunctionList(ctx, proto,
					   nsq_classes[k].proto_funcs,
					   *nsq_classes[k].proto_funcs_len);
	}
	JS_DefinePropertyValue(ctx, proto, to_string_tag,
			       JS_NewString(ctx, name), JS_PROP_CONFIGURABLE);
	if (k == NSQ_XCLASS_SVG_ELEMENT) {
		JSAtom a = JS_NewAtom(ctx, "dataset");

		JS_DefinePropertyGetSet(ctx, proto, a,
			JS_NewCFunction(ctx, nsq_svg_dataset, "get dataset", 0),
			JS_UNDEFINED,
			JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
		JS_FreeAtom(ctx, a);
	}

	/* interface object */
	ctor = JS_NewCFunctionMagic(ctx, nsq_interface_ctor, name,
				    0, JS_CFUNC_constructor_magic, k);
	if (JS_IsException(ctor)) {
		JS_FreeValue(ctx, proto);
		return false;
	}
	if (parent != NSQ_CLASS_NONE && JS_IsObject(t->ctors[parent])) {
		JS_SetPrototype(ctx, ctor, t->ctors[parent]);
	} else {
		JS_SetPrototype(ctx, ctor, function_proto);
	}
	JS_SetConstructor(ctx, ctor, proto);
	if (k < NSQ_CLASS__COUNT) {
		JS_SetPropertyFunctionList(ctx, ctor,
					   nsq_classes[k].ctor_funcs,
					   *nsq_classes[k].ctor_funcs_len);
	}
	t->ctors[k] = JS_DupValue(ctx, ctor);

	if (!nsq_is_unimplemented(name)) {
		JS_DefinePropertyValueStr(ctx, global, name,
					  JS_DupValue(ctx, ctor),
					  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
	}
	JS_FreeValue(ctx, ctor);

	/* the prototype hook runs last, on the finished prototype */
	if (k < NSQ_CLASS__COUNT && nsq_classes[k].proto_hook != NULL) {
		nsq_classes[k].proto_hook(ctx, proto);
	}

	if (is_global) {
		JS_SetPrototype(ctx, global, proto);
		JS_FreeValue(ctx, proto);
	} else {
		/* takes the reference */
		JS_SetClassProto(ctx, nsq_any_class_id(k), proto);
	}
	return true;
}

bool nsq_realm_setup(jsthread *t)
{
	JSContext *ctx = t->ctx;
	JSValue global, tmp, object_proto, function_proto, sym, tag;
	JSAtom to_string_tag;
	bool ok = true;
	int k;

	for (k = 0; k < NSQ_ALL_CLASSES; k++) {
		t->ctors[k] = JS_UNDEFINED;
	}
	t->generics = JS_UNDEFINED;
	t->dom_exception = JS_UNDEFINED;

	global = JS_GetGlobalObject(ctx);
	t->regexp = JS_GetPropertyStr(ctx, global, "RegExp");
	tmp = JS_GetPropertyStr(ctx, t->regexp, "prototype");
	t->regexp_test = JS_GetPropertyStr(ctx, tmp, "test");
	JS_FreeValue(ctx, tmp);
	tmp = JS_NewObject(ctx);
	object_proto = JS_GetPrototype(ctx, tmp);
	JS_FreeValue(ctx, tmp);
	tmp = JS_GetPropertyStr(ctx, global, "Function");
	function_proto = JS_GetPropertyStr(ctx, tmp, "prototype");
	JS_FreeValue(ctx, tmp);
	sym = JS_GetPropertyStr(ctx, global, "Symbol");
	tag = JS_GetPropertyStr(ctx, sym, "toStringTag");
	to_string_tag = JS_ValueToAtom(ctx, tag);
	JS_FreeValue(ctx, tag);
	JS_FreeValue(ctx, sym);

	/* generated classes are already parents-first; SVGElement goes
	 * after Element, which is all it needs */
	for (k = 0; k < NSQ_ALL_CLASSES && ok; k++) {
		ok = nsq_realm_class(t, global, object_proto, function_proto,
				     to_string_tag, k);
	}

	if (ok) {
		nsq_lists_realm_setup(ctx);
	}

	JS_FreeAtom(ctx, to_string_tag);
	JS_FreeValue(ctx, function_proto);
	JS_FreeValue(ctx, object_proto);
	JS_FreeValue(ctx, global);
	return ok;
}

void nsq_realm_teardown(jsthread *t)
{
	int k;

	nsq_events_realm_teardown(t);
	nsq_ptrmap_free(t->ctx, &t->events);
	nsq_ptrmap_free(t->ctx, &t->nodes);
	for (k = 0; k < NSQ_ALL_CLASSES; k++) {
		JS_FreeValue(t->ctx, t->ctors[k]);
		t->ctors[k] = JS_UNDEFINED;
	}
	JS_FreeValue(t->ctx, t->generics);
	t->generics = JS_UNDEFINED;
	JS_FreeValue(t->ctx, t->dom_exception);
	t->dom_exception = JS_UNDEFINED;
	JS_FreeValue(t->ctx, t->regexp);
	t->regexp = JS_UNDEFINED;
	JS_FreeValue(t->ctx, t->regexp_test);
	t->regexp_test = JS_UNDEFINED;
	JS_FreeValue(t->ctx, t->is_trusted_get);
	t->is_trusted_get = JS_UNDEFINED;
	JS_FreeValue(t->ctx, t->domrect_proto);
	t->domrect_proto = JS_UNDEFINED;
	JS_FreeValue(t->ctx, t->proxies);
	t->proxies = JS_UNDEFINED;
	free(t->clip_sel);
	t->clip_sel = NULL;
	t->clip_sel_len = 0;
}

JSValue nsq_thread_global(JSContext *ctx, jsthread *thread)
{
	if (thread == NULL || thread->ctx == NULL || thread->closed ||
	    JS_GetRuntime(thread->ctx) != JS_GetRuntime(ctx)) {
		return JS_UNDEFINED;
	}
	return JS_GetGlobalObject(thread->ctx);
}

JSValue nsq_node_in(JSContext *ctx, jsthread *thread, struct dom_node *node)
{
	if (thread == NULL || thread->ctx == NULL || thread->closed ||
	    JS_GetRuntime(thread->ctx) != JS_GetRuntime(ctx)) {
		return JS_NULL;
	}
	return nsq_node(thread->ctx, node);
}

void nsq_set_clip_selection(JSContext *ctx, const char *s, size_t len)
{
	jsthread *t = nsq_thread(ctx);
	char *copy = NULL;

	if (t == NULL) {
		return;
	}
	if (s != NULL && len > 0 && (copy = malloc(len + 1)) != NULL) {
		memcpy(copy, s, len);
		copy[len] = '\0';
	}
	free(t->clip_sel);
	t->clip_sel = copy;
	t->clip_sel_len = copy != NULL ? len : 0;
}

const char *nsq_clip_selection(JSContext *ctx, size_t *len)
{
	jsthread *t = nsq_thread(ctx);

	if (t == NULL || t->clip_sel == NULL) {
		*len = 0;
		return NULL;
	}
	*len = t->clip_sel_len;
	return t->clip_sel;
}

int nsq_regexp_test(JSContext *ctx, const char *pattern, const char *flags,
		    const char *value)
{
	jsthread *t = nsq_thread(ctx);
	JSValue args[2], re, r;
	int ret;

	if (t == NULL || !JS_IsFunction(ctx, t->regexp)) {
		return -1;
	}
	args[0] = JS_NewString(ctx, pattern);
	args[1] = JS_NewString(ctx, flags);
	re = JS_CallConstructor(ctx, t->regexp, 2, (JSValueConst *)args);
	JS_FreeValue(ctx, args[0]);
	JS_FreeValue(ctx, args[1]);
	if (JS_IsException(re)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		return -1;
	}
	args[0] = JS_NewString(ctx, value);
	r = JS_Call(ctx, t->regexp_test, re, 1, (JSValueConst *)args);
	JS_FreeValue(ctx, args[0]);
	JS_FreeValue(ctx, re);
	if (JS_IsException(r)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		return -1;
	}
	ret = JS_ToBool(ctx, r) > 0 ? 1 : 0;
	JS_FreeValue(ctx, r);
	return ret;
}

/* ---- heaps ---- */

/* newlib has no malloc_usable_size, and QuickJS's memory limit needs block
 * sizes: each block carries its size in a header. */
#define NSQ_MEM_HDR 16u
#define NSQ_MEM_MIN (64u * 1024u * 1024u)
#define NSQ_MEM_MAX (1024u * 1024u * 1024u)

static void *nsq_mem_wrap(void *p, size_t size)
{
	if (p == NULL) {
		return NULL;
	}
	*(size_t *)p = size;
	return (char *)p + NSQ_MEM_HDR;
}

static void *nsq_mem_malloc(void *opaque, size_t size)
{
	(void)opaque;
	if (size > SIZE_MAX - NSQ_MEM_HDR) {
		return NULL;
	}
	return nsq_mem_wrap(malloc(size + NSQ_MEM_HDR), size);
}

static void *nsq_mem_calloc(void *opaque, size_t count, size_t size)
{
	(void)opaque;
	if (size != 0 && count > (SIZE_MAX - NSQ_MEM_HDR) / size) {
		return NULL;
	}
	return nsq_mem_wrap(calloc(1, count * size + NSQ_MEM_HDR),
			    count * size);
}

static void nsq_mem_free(void *opaque, void *ptr)
{
	(void)opaque;
	if (ptr != NULL) {
		free((char *)ptr - NSQ_MEM_HDR);
	}
}

static void *nsq_mem_realloc(void *opaque, void *ptr, size_t size)
{
	if (ptr == NULL) {
		return nsq_mem_malloc(opaque, size);
	}
	if (size > SIZE_MAX - NSQ_MEM_HDR) {
		return NULL;
	}
	return nsq_mem_wrap(realloc((char *)ptr - NSQ_MEM_HDR,
				    size + NSQ_MEM_HDR), size);
}

static size_t nsq_mem_size(const void *ptr)
{
	return ptr != NULL
		? *(const size_t *)((const char *)ptr - NSQ_MEM_HDR) : 0;
}

static const JSMallocFunctions nsq_mem_funcs = {
	.js_calloc = nsq_mem_calloc,
	.js_malloc = nsq_mem_malloc,
	.js_free = nsq_mem_free,
	.js_realloc = nsq_mem_realloc,
	.js_malloc_usable_size = nsq_mem_size,
};

#ifdef _KOLIBRIOS
extern unsigned int nsk_total_ram_kb(void);
extern uintptr_t nsk_stack_base(void);
#endif

static void nsq_runtime_limits(JSRuntime *rt)
{
	size_t limit = 256u * 1024u * 1024u;

#ifdef _KOLIBRIOS
	{
		/* half of RAM, and the stack the thread actually has: the
		 * default assumes more than the window thread is given */
		uintptr_t base = nsk_stack_base();
		uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
		const uintptr_t reserve = 3u * 1024u * 1024u;

		limit = (size_t)(nsk_total_ram_kb() / 2u) * 1024u;
		JS_UpdateStackTop(rt);
		if (base != 0 && sp > base + reserve) {
			JS_SetMaxStackSize(rt, (size_t)(sp - (base + reserve)));
		}
	}
#endif
	if (limit < NSQ_MEM_MIN) limit = NSQ_MEM_MIN;
	if (limit > NSQ_MEM_MAX) limit = NSQ_MEM_MAX;
	JS_SetMemoryLimit(rt, limit);
}

static nserror nsq_heap_init_runtime(jsheap *heap)
{
	heap->rt = JS_NewRuntime2(&nsq_mem_funcs, NULL);
	if (heap->rt == NULL) {
		return NSERROR_NOMEM;
	}
	JS_SetRuntimeOpaque(heap->rt, heap);
	nsq_runtime_limits(heap->rt);
	if (!nsq_register_classes(heap->rt)) {
		JS_FreeRuntime(heap->rt);
		heap->rt = NULL;
		return NSERROR_INIT_FAILED;
	}
	JS_SetInterruptHandler(heap->rt, nsq_interrupt_handler, heap);
	return NSERROR_OK;
}

/* exported interface documented in js.h */
nserror js_newheap(int timeout, jsheap **heap)
{
	jsheap *ret = calloc(1, sizeof(*ret));
	nserror err;

	*heap = NULL;
	if (ret == NULL) {
		return NSERROR_NOMEM;
	}
	/* script_timeout, clamped: under 5 s nothing works, over an hour
	 * nobody waits */
	if (timeout > 0) {
		if (timeout < 5) timeout = 5;
		if (timeout > 3600) timeout = 3600;
		ret->exec_timeout_ms = (uint64_t)timeout * 1000u;
	}
	err = nsq_heap_init_runtime(ret);
	if (err != NSERROR_OK) {
		free(ret);
		return err;
	}
	*heap = ret;
	return NSERROR_OK;
}
