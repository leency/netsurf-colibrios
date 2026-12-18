/*
 * Events: wrappers, listener lists, on<type> handlers, dispatch from libdom
 * and the Window's own dispatch.
 *
 * Listeners live in C, in the EventTarget's private data: one entry per
 * event type, each with its listener list. libdom gets two listeners per
 * (node, type) -- one per phase -- that call back into this file, which then
 * walks the JS listeners itself. The on<type> handler is a listener in that
 * list (DOM: "event handler" is registered at the position it was first
 * set), so order among handlers and listeners is the spec's.
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <nsutils/time.h>

#include "utils/log.h"
#include "utils/corestrings.h"
#include "html/html.h"
#include "html/shadow.h"

#include "javascript/js.h"
#include "javascript/quickjs/qjs.h"
#include "javascript/quickjs/qjs_internal.h"
#include "javascript/quickjs/nsk_forms.h"
#include "quickjs/private.h"

#include "kolibrios/kolibri_prof.h"

extern void nsk_log(const char *);
extern bool nsk_click_default_action(struct dom_node *node);
extern dom_event *nsk_pointer_click_evt;
extern int nsk_dom_trace_ever;

/* ---- listener records ---- */

struct nsq_listener {
	unsigned int refs;	/**< the list's, plus each dispatch snapshot */
	unsigned int flags;	/**< NSQ_LF_* */
	bool removed;		/**< no longer in the list: skip it */
	JSValue cb;		/**< owned; undefined for the handler slot */
};

struct nsq_evtype {
	struct nsq_evtype *next;
	dom_string *type;		/**< interned */

	/** libdom listeners added to the node for this type (refs) */
	dom_event_listener *dl[2];
	bool window_noted;

	bool handler_set;		/**< the IDL attribute was assigned */
	JSValue handler;		/**< ...to this (object or null) */
	struct dom_node *inline_el;	/**< content attribute source, if not
					 * the target itself (body -> Window) */
	dom_string *inline_src;		/**< text inline_fn was compiled from */
	JSValue inline_fn;
	struct nsq_listener *slot;	/**< the handler's place in the list */

	struct nsq_listener **v;
	unsigned int n, cap;
};

static void nsq_listener_unref(JSRuntime *rt, struct nsq_listener *l)
{
	if (--l->refs == 0) {
		JS_FreeValueRT(rt, l->cb);
		free(l);
	}
}

static struct nsq_evtype *nsq_evtype_find(event_target_private_t *priv,
					  dom_string *type)
{
	struct nsq_evtype *e;

	for (e = priv->evtypes; e != NULL; e = e->next) {
		if (e->type == type || dom_string_isequal(e->type, type)) {
			return e;
		}
	}
	return NULL;
}

static struct nsq_evtype *nsq_evtype_get(event_target_private_t *priv,
					 dom_string *type)
{
	struct nsq_evtype *e = nsq_evtype_find(priv, type);
	dom_string *itype = NULL;

	if (e != NULL) {
		return e;
	}
	if (dom_string_create_interned((const uint8_t *) dom_string_data(type),
				       dom_string_byte_length(type),
				       &itype) != DOM_NO_ERR) {
		return NULL;
	}
	e = calloc(1, sizeof(*e));
	if (e == NULL) {
		dom_string_unref(itype);
		return NULL;
	}
	e->type = itype;
	e->handler = JS_UNDEFINED;
	e->inline_fn = JS_UNDEFINED;
	e->next = priv->evtypes;
	priv->evtypes = e;
	return e;
}

static bool nsq_evtype_append(struct nsq_evtype *e, struct nsq_listener *l)
{
	if (e->n == e->cap) {
		unsigned int cap = e->cap ? e->cap * 2 : 4;
		struct nsq_listener **v = realloc(e->v, cap * sizeof(*v));
		if (v == NULL) {
			return false;
		}
		e->v = v;
		e->cap = cap;
	}
	e->v[e->n++] = l;
	return true;
}

/** Take l out of the list; it stays alive while a dispatch holds it. */
static void nsq_evtype_remove(JSRuntime *rt, struct nsq_evtype *e,
			      struct nsq_listener *l)
{
	unsigned int i;

	for (i = 0; i < e->n; i++) {
		if (e->v[i] == l) {
			memmove(&e->v[i], &e->v[i + 1],
				(e->n - i - 1) * sizeof(e->v[0]));
			e->n--;
			l->removed = true;
			if (e->slot == l) {
				e->slot = NULL;
			}
			nsq_listener_unref(rt, l);
			return;
		}
	}
}

/** Add the handler's slot at the end of the list, if it has none. */
static void nsq_evtype_activate_handler(struct nsq_evtype *e)
{
	struct nsq_listener *l;

	if (e->slot != NULL) {
		return;
	}
	l = calloc(1, sizeof(*l));
	if (l == NULL) {
		return;
	}
	l->refs = 1;
	l->flags = NSQ_LF_HANDLER;
	l->cb = JS_UNDEFINED;
	if (!nsq_evtype_append(e, l)) {
		free(l);
		return;
	}
	e->slot = l;
}

/* exported interface documented in qjs.h */
void nsq_evtypes_detach(struct nsq_evtype *list, struct dom_node *node)
{
	struct nsq_evtype *e;
	int cap;

	for (e = list; e != NULL; e = e->next) {
		for (cap = 0; cap < 2; cap++) {
			if (e->dl[cap] == NULL) {
				continue;
			}
			if (node != NULL) {
				(void) dom_event_target_remove_event_listener(
					node, e->type, e->dl[cap], cap != 0);
			}
			dom_event_listener_unref(e->dl[cap]);
			e->dl[cap] = NULL;
		}
	}
}

/* exported interface documented in qjs.h */
void nsq_evtypes_free(JSRuntime *rt, struct nsq_evtype **list)
{
	struct nsq_evtype *e = *list;

	*list = NULL;
	while (e != NULL) {
		struct nsq_evtype *next = e->next;
		unsigned int i;

		nsq_evtypes_detach(e, NULL);	/* refs only, node is gone */
		for (i = 0; i < e->n; i++) {
			e->v[i]->removed = true;
			nsq_listener_unref(rt, e->v[i]);
		}
		free(e->v);
		JS_FreeValueRT(rt, e->handler);
		JS_FreeValueRT(rt, e->inline_fn);
		if (e->inline_src != NULL) {
			dom_string_unref(e->inline_src);
		}
		if (e->inline_el != NULL) {
			dom_node_unref(e->inline_el);
		}
		dom_string_unref(e->type);
		free(e);
		e = next;
	}
}

/* exported interface documented in qjs.h */
void nsq_evtypes_mark(JSRuntime *rt, struct nsq_evtype *list,
		      JS_MarkFunc *mark_func)
{
	struct nsq_evtype *e;
	unsigned int i;

	for (e = list; e != NULL; e = e->next) {
		JS_MarkValue(rt, e->handler, mark_func);
		JS_MarkValue(rt, e->inline_fn, mark_func);
		for (i = 0; i < e->n; i++) {
			JS_MarkValue(rt, e->v[i]->cb, mark_func);
		}
	}
}

/* ---- event wrappers ---- */

static bool nsq_type_is_pointer(dom_string *type)
{
	return dom_string_isequal(type, corestring_dom_pointerdown) ||
		dom_string_isequal(type, corestring_dom_pointerup) ||
		dom_string_isequal(type, corestring_dom_pointermove) ||
		dom_string_isequal(type, corestring_dom_pointerover) ||
		dom_string_isequal(type, corestring_dom_pointerout) ||
		dom_string_isequal(type, corestring_dom_pointerenter) ||
		dom_string_isequal(type, corestring_dom_pointerleave) ||
		dom_string_isequal(type, corestring_dom_pointercancel) ||
		dom_string_isequal(type, corestring_dom_gotpointercapture) ||
		dom_string_isequal(type, corestring_dom_lostpointercapture);
}

/**
 * The interface an event is wrapped as.
 *
 * Keyboard and mouse events by libdom class, not by type: a script's
 * `new Event('click')` is a plain dom_event, and the MouseEvent accessors
 * would read fields it does not have. Pointer and wheel are mouse events
 * with a wider interface, picked by type. click/contextmenu are
 * PointerEvents when trusted or synthesised by el.click() (Firefox does
 * the same), a script's own new MouseEvent('click') stays a MouseEvent.
 */
static int nsq_event_class(dom_event *evt)
{
	dom_string *type = NULL;
	int k = NSQ_CLASS_EVENT;

	if (dom_event_is_keyboard_event(evt)) {
		return NSQ_CLASS_KEYBOARD_EVENT;
	}
	if (dom_event_is_custom_event(evt)) {
		return NSQ_CLASS_CUSTOM_EVENT;
	}
	if (dom_event_get_type(evt, &type) != DOM_NO_ERR || type == NULL) {
		return dom_event_is_mouse_event(evt) ? NSQ_CLASS_MOUSE_EVENT :
			dom_event_is_ui_event(evt) ? NSQ_CLASS_UI_EVENT :
			NSQ_CLASS_EVENT;
	}
	if (dom_event_is_mouse_event(evt)) {
		k = NSQ_CLASS_MOUSE_EVENT;
		if (nsq_type_is_pointer(type)) {
			k = NSQ_CLASS_POINTER_EVENT;
		} else if (dom_string_isequal(type, corestring_dom_wheel)) {
			k = NSQ_CLASS_WHEEL_EVENT;
		} else if (dom_string_isequal(type, corestring_dom_click) ||
			   dom_string_isequal(type,
					      corestring_dom_contextmenu)) {
			bool trusted = false;
			dom_event_get_is_trusted(evt, &trusted);
			if (trusted || evt == nsk_pointer_click_evt) {
				k = NSQ_CLASS_POINTER_EVENT;
			}
		}
	} else if (dom_event_is_ui_event(evt)) {
		k = NSQ_CLASS_UI_EVENT;
	} else if (dom_string_isequal(type, corestring_dom_DOMNodeInserted) ||
		   dom_string_isequal(type, corestring_dom_DOMNodeRemoved) ||
		   dom_string_isequal(type, corestring_dom_DOMAttrModified) ||
		   dom_string_isequal(type,
				corestring_dom_DOMCharacterDataModified)) {
		/* relatedNode/prevValue are the whole payload of the four
		 * mutation events libdom raises by itself */
		k = NSQ_CLASS_MUTATION_EVENT;
	}
	dom_string_unref(type);
	return k;
}

/* exported interface documented in qjs.h */
JSValue nsq_event(JSContext *ctx, struct dom_event *evt)
{
	return nsq_event_as(ctx, evt, -1);
}

/* exported interface documented in qjs.h */
JSValue nsq_event_as(JSContext *ctx, struct dom_event *evt, int klass)
{
	jsthread *t = nsq_thread(ctx);
	JSValue obj;

	if (evt == NULL) {
		return JS_NULL;
	}
	obj = nsq_ptrmap_get(ctx, &t->events, evt);
	if (!JS_IsUndefined(obj)) {
		return obj;
	}
	if (klass < 0) {
		klass = nsq_event_class(evt);
	}
	obj = nsq_classes[klass].new1(ctx, evt);
	if (JS_IsException(obj)) {
		return obj;
	}
	if (!nsq_ptrmap_put(ctx, &t->events, evt, obj)) {
		JS_FreeValue(ctx, obj);
		return JS_ThrowOutOfMemory(ctx);
	}
	return obj;
}

static JSValue nsq_is_trusted_get(JSContext *ctx, JSValueConst this_val,
				  int argc, JSValueConst *argv)
{
	event_private_t *priv = nsq_unwrap(this_val, NSQ_CLASS_EVENT);
	bool ret = false;

	(void) argc; (void) argv;
	if (priv != NULL && priv->evt != NULL) {
		dom_event_get_is_trusted(priv->evt, &ret);
	}
	return JS_NewBool(ctx, ret);
}

/* exported interface documented in qjs.h */
void nsq_event_own_is_trusted(JSContext *ctx, JSValueConst obj)
{
	jsthread *t = nsq_thread(ctx);
	JSAtom atom;

	if (t == NULL) {
		return;
	}
	if (!JS_IsFunction(ctx, t->is_trusted_get)) {
		t->is_trusted_get = JS_NewCFunction(ctx, nsq_is_trusted_get,
						    "get isTrusted", 0);
		if (JS_IsException(t->is_trusted_get)) {
			JS_FreeValue(ctx, JS_GetException(ctx));
			t->is_trusted_get = JS_UNDEFINED;
			return;
		}
	}
	atom = JS_NewAtom(ctx, "isTrusted");
	JS_DefineProperty(ctx, obj, atom, JS_UNDEFINED, t->is_trusted_get,
			  JS_UNDEFINED, JS_PROP_HAS_GET | JS_PROP_HAS_ENUMERABLE |
			  JS_PROP_ENUMERABLE | JS_PROP_HAS_CONFIGURABLE);
	JS_FreeAtom(ctx, atom);
}

/* exported interface documented in js.h */
void js_event_cleanup(jsthread *thread, struct dom_event *evt)
{
	if (thread == NULL || evt == NULL || thread->ctx == NULL) {
		return;
	}
	nsq_ptrmap_del(thread->ctx, &thread->events, evt);
}

/* ---- Event.target / currentTarget off the node tree ---- */

/* exported interface documented in qjs.h */
JSValue nsq_event_target_value(JSContext *ctx, struct dom_event *evt,
			       bool current)
{
	jsthread *t = nsq_thread(ctx);
	struct nsq_evpass *p;
	dom_node *et = NULL, *cur = NULL, *seen;
	JSValue r;

	for (p = t->evpass; p != NULL; p = p->prev) {
		if (p->evt != evt) {
			continue;
		}
		if (current) {
			return JS_DupValue(ctx, p->current);
		}
		if (!JS_IsUndefined(p->target)) {
			return JS_DupValue(ctx, p->target);
		}
		break;		/* a node event on the Window's turn */
	}

	if (current && p == NULL) {
		if (dom_event_get_current_target(evt, &cur) != DOM_NO_ERR ||
		    cur == NULL) {
			return JS_NULL;
		}
		r = nsq_node(ctx, cur);
		dom_node_unref(cur);
		return r;
	}

	/* target, retargeted against the current target's tree (the
	 * Window is outside every shadow tree: cur NULL crosses them all) */
	if (dom_event_get_target(evt, &et) != DOM_NO_ERR || et == NULL) {
		return JS_NULL;
	}
	if (p == NULL) {
		if (dom_event_get_current_target(evt, &cur) != DOM_NO_ERR) {
			cur = NULL;
		}
		if (cur == NULL) {
			r = nsq_node(ctx, et);
			dom_node_unref(et);
			return r;
		}
	}
	seen = html_shadow_retarget(et, cur);
	r = nsq_node(ctx, seen != NULL ? seen : et);
	if (seen != NULL) {
		dom_node_unref(seen);
	}
	if (cur != NULL) {
		dom_node_unref(cur);
	}
	dom_node_unref(et);
	return r;
}

static void nsq_evpass_push(jsthread *t, struct nsq_evpass *p,
			    dom_event *evt, JSValueConst target,
			    JSValueConst current)
{
	p->evt = evt;
	p->target = target;
	p->current = current;
	p->prev = t->evpass;
	t->evpass = p;
}

static void nsq_evpass_pop(jsthread *t, struct nsq_evpass *p)
{
	t->evpass = p->prev;
}

/* ---- window.event ---- */

/* Assignment, not definition: a page's own top-level `var event` is
 * non-configurable, and quietly losing to it is the right failure. */
static void nsq_set_window_event(JSContext *ctx, JSValue v)
{
	JSValue g = JS_GetGlobalObject(ctx);

	if (JS_SetPropertyStr(ctx, g, "event", v) < 0) {
		JS_FreeValue(ctx, JS_GetException(ctx));
	}
	JS_FreeValue(ctx, g);
}

static JSValue nsq_window_event_enter(JSContext *ctx, JSValueConst ev)
{
	JSValue g = JS_GetGlobalObject(ctx);
	JSValue prev = JS_GetPropertyStr(ctx, g, "event");

	JS_FreeValue(ctx, g);
	if (JS_IsException(prev)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		prev = JS_UNDEFINED;
	}
	nsq_set_window_event(ctx, JS_DupValue(ctx, ev));
	return prev;
}

static void nsq_window_event_leave(JSContext *ctx, JSValue prev)
{
	nsq_set_window_event(ctx, prev);
}

/* ---- on<type> ---- */

#define NSQ_ONNAME_SLOTS 32
static struct {
	dom_string *type;
	dom_string *onname;
} nsq_onname_cache[NSQ_ONNAME_SLOTS];
static unsigned int nsq_onname_next;

/** "on" + type, cached: asked on every dispatch to every element. */
static dom_string *nsq_onname(dom_string *type)
{
	dom_string *onname = NULL;
	unsigned int i;

	for (i = 0; i < NSQ_ONNAME_SLOTS; i++) {
		if (nsq_onname_cache[i].type != NULL &&
		    dom_string_isequal(nsq_onname_cache[i].type, type)) {
			return dom_string_ref(nsq_onname_cache[i].onname);
		}
	}
	if (dom_string_concat(corestring_dom_on, type, &onname) != DOM_NO_ERR) {
		return NULL;
	}
	i = nsq_onname_next;
	nsq_onname_next = (i + 1) % NSQ_ONNAME_SLOTS;
	if (nsq_onname_cache[i].type != NULL) {
		dom_string_unref(nsq_onname_cache[i].type);
		dom_string_unref(nsq_onname_cache[i].onname);
	}
	nsq_onname_cache[i].type = dom_string_ref(type);
	nsq_onname_cache[i].onname = dom_string_ref(onname);
	return onname;
}

/**
 * Compile an event handler content attribute, in the scope HTML gives it:
 * the element, then its form owner, then the document, then the global.
 * `onclick="submit()"` inside a form is the form's submit.
 */
static JSValue nsq_compile_inline(JSContext *ctx, dom_node *el,
				  dom_string *type, dom_string *src)
{
	static const char head[] =
		"(function(d,f,e){with(d)with(f||{})with(e)"
		"return function(event){\n";
	static const char tail[] = "\n};})";
	size_t slen = dom_string_byte_length(src);
	size_t len = sizeof(head) - 1 + slen + sizeof(tail) - 1;
	char *code = malloc(len + 1);
	char name[48];
	dom_document *doc = NULL;
	JSValue maker, args[3], fn;

	if (code == NULL) {
		return JS_NULL;
	}
	memcpy(code, head, sizeof(head) - 1);
	memcpy(code + sizeof(head) - 1, dom_string_data(src), slen);
	memcpy(code + sizeof(head) - 1 + slen, tail, sizeof(tail));
	snprintf(name, sizeof(name), "on%.*s handler",
		 (int) dom_string_byte_length(type), dom_string_data(type));

	maker = JS_Eval(ctx, code, len, name, JS_EVAL_TYPE_GLOBAL);
	free(code);
	if (JS_IsException(maker)) {
		nsq_report_exception(ctx, name);
		return JS_NULL;
	}

	args[2] = nsq_node(ctx, el);
	args[1] = JS_IsObject(args[2]) ?
		JS_GetPropertyStr(ctx, args[2], "form") : JS_NULL;
	if (JS_IsException(args[1])) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		args[1] = JS_NULL;
	} else if (!JS_IsObject(args[1])) {
		JS_FreeValue(ctx, args[1]);
		args[1] = JS_NULL;
	}
	args[0] = JS_NULL;
	if (dom_node_get_owner_document(el, &doc) == DOM_NO_ERR &&
	    doc != NULL) {
		args[0] = nsq_node(ctx, (dom_node *) doc);
		dom_node_unref(doc);
	}
	if (!JS_IsObject(args[0])) {
		JS_FreeValue(ctx, args[0]);
		args[0] = JS_NewObject(ctx);
	}
	if (!JS_IsObject(args[2])) {
		JS_FreeValue(ctx, args[2]);
		args[2] = JS_NewObject(ctx);
	}

	fn = JS_Call(ctx, maker, JS_UNDEFINED, 3, (JSValueConst *) args);
	JS_FreeValue(ctx, maker);
	JS_FreeValue(ctx, args[0]);
	JS_FreeValue(ctx, args[1]);
	JS_FreeValue(ctx, args[2]);
	if (JS_IsException(fn)) {
		nsq_report_exception(ctx, name);
		return JS_NULL;
	}
	return fn;
}

/**
 * The current value of an event handler (HTML "getting the current value
 * of the event handler"): the IDL value if one was assigned, else the
 * compiled content attribute, else null. The compiled function is kept
 * with the text it came from and reused while the attribute says the same.
 *
 * An empty attribute is no handler: compiling `function(event){}` per
 * dispatch was what hung chatgpt.com's hydration loop.
 */
static JSValue nsq_handler_value(JSContext *ctx, struct nsq_evtype *e,
				 dom_node *node)
{
	dom_node *el = e->inline_el != NULL ? e->inline_el : node;
	dom_node_type nt;
	dom_string *onname, *src = NULL;

	if (e->handler_set) {
		return JS_DupValue(ctx, e->handler);
	}
	if (el == NULL ||
	    dom_node_get_node_type(el, &nt) != DOM_NO_ERR ||
	    nt != DOM_ELEMENT_NODE) {
		return JS_NULL;
	}
	onname = nsq_onname(e->type);
	if (onname == NULL) {
		return JS_NULL;
	}
	if (dom_element_get_attribute((dom_element *) el, onname, &src) !=
			DOM_NO_ERR) {
		src = NULL;
	}
	dom_string_unref(onname);
	if (src == NULL || dom_string_byte_length(src) == 0) {
		if (src != NULL) {
			dom_string_unref(src);
		}
		return JS_NULL;
	}
	if (e->inline_src != NULL && dom_string_isequal(e->inline_src, src)) {
		dom_string_unref(src);
		return JS_DupValue(ctx, e->inline_fn);
	}
	JS_FreeValue(ctx, e->inline_fn);
	e->inline_fn = nsq_compile_inline(ctx, el, e->type, src);
	if (e->inline_src != NULL) {
		dom_string_unref(e->inline_src);
	}
	e->inline_src = src;
	return JS_DupValue(ctx, e->inline_fn);
}

/* ---- libdom registration ---- */

static void nsq_dom_bubble_cb(dom_event *evt, void *pw);
static void nsq_dom_capture_cb(dom_event *evt, void *pw);

/* Only its address matters: a flag for html_css_link_media_deferred(). */
static const char nsk_link_load_handler;

/* The event types any window.addEventListener() named, across realms: the
 * gate that keeps the Window's turn on a node event's path free when nobody
 * listens there (mutation events for every parsed node, every mousemove). */
#define NSQ_WINTYPES 96
static dom_string *nsq_wintypes[NSQ_WINTYPES];
static unsigned int nsq_wintypes_n;
static bool nsq_wintypes_full;

static void nsq_window_note_type(dom_string *type)
{
	unsigned int i;

	if (nsq_wintypes_full) {
		return;
	}
	for (i = 0; i < nsq_wintypes_n; i++) {
		if (dom_string_isequal(nsq_wintypes[i], type)) {
			return;
		}
	}
	if (nsq_wintypes_n < NSQ_WINTYPES) {
		nsq_wintypes[nsq_wintypes_n++] = dom_string_ref(type);
	} else {
		nsq_wintypes_full = true;
	}
}

static bool nsq_window_type_noted(dom_string *type)
{
	unsigned int i;

	if (nsq_wintypes_full) {
		return true;
	}
	for (i = 0; i < nsq_wintypes_n; i++) {
		if (dom_string_isequal(nsq_wintypes[i], type)) {
			return true;
		}
	}
	return false;
}

/**
 * Make sure dispatch reaches this file for type e on the target: two libdom
 * listeners on a node (one per phase), or the Window's type gate.
 */
static void nsq_evtype_hook(JSContext *ctx, event_target_private_t *priv,
			    struct nsq_evtype *e)
{
	jsthread *t = nsq_thread(ctx);
	dom_node *node;
	int cap;

	if (!priv->is_node) {
		if (!e->window_noted && priv == &t->win->parent) {
			e->window_noted = true;
			nsq_window_note_type(e->type);
		}
		return;
	}
	if (e->dl[0] != NULL) {
		return;
	}
	node = ((node_private_t *) priv)->node;

	/* The async-CSS idiom: a scripted <link rel=stylesheet media=print>
	 * that waits for its load event from a property handler or a
	 * listener. The fetch decision sees only content attributes, so the
	 * element is marked as having someone standing by (oracle.com). */
	if (dom_string_isequal(e->type, corestring_dom_load) ||
	    dom_string_isequal(e->type, corestring_dom_error)) {
		dom_html_element_type tag;
		dom_node_type nt;
		if (dom_node_get_node_type(node, &nt) == DOM_NO_ERR &&
		    nt == DOM_ELEMENT_NODE &&
		    dom_html_element_get_tag_type((dom_element *) node, &tag) ==
				DOM_NO_ERR &&
		    tag == DOM_HTML_ELEMENT_TYPE_LINK) {
			void *old = NULL;
			(void) dom_node_set_user_data(node,
				corestring_dom___ns_key_link_load_handler,
				(void *) &nsk_link_load_handler, NULL, &old);
		}
	}

	for (cap = 0; cap < 2; cap++) {
		dom_event_listener *l = NULL;
		if (dom_event_listener_create(cap ? nsq_dom_capture_cb :
					      nsq_dom_bubble_cb,
					      t, &l) != DOM_NO_ERR) {
			break;
		}
		if (dom_event_target_add_event_listener(node, e->type, l,
							cap != 0) !=
				DOM_NO_ERR) {
			dom_event_listener_unref(l);
			break;
		}
		e->dl[cap] = l;
	}
}

static event_target_private_t *nsq_et_priv(JSValueConst obj)
{
	return nsq_unwrap(obj, NSQ_CLASS_EVENT_TARGET);
}

/* exported interface documented in qjs.h */
void nsq_register_event_listener_for(JSContext *ctx, struct dom_element *ele,
				     dom_string *type, bool capture)
{
	jsthread *t = nsq_thread(ctx);
	event_target_private_t *priv;
	struct nsq_evtype *e;
	JSValue obj = JS_UNDEFINED;

	(void) capture;
	if (ele == NULL) {
		priv = &t->win->parent;
	} else {
		obj = nsq_node(ctx, (dom_node *) ele);
		priv = nsq_et_priv(obj);
	}
	if (priv != NULL && (e = nsq_evtype_get(priv, type)) != NULL) {
		nsq_evtype_hook(ctx, priv, e);
	}
	JS_FreeValue(ctx, obj);
}

/* exported interface documented in qjs.h */
JSValue nsq_event_handler_get(JSContext *ctx, void *etpriv, dom_string *type)
{
	event_target_private_t *priv = etpriv;
	struct nsq_evtype *e = nsq_evtype_find(priv, type);
	dom_node *node = priv->is_node ? ((node_private_t *) priv)->node : NULL;

	if (e != NULL) {
		return nsq_handler_value(ctx, e, node);
	}
	if (node != NULL) {
		/* never registered, but there may be a content attribute
		 * nobody dispatched to yet */
		e = nsq_evtype_get(priv, type);
		if (e != NULL) {
			return nsq_handler_value(ctx, e, node);
		}
	}
	return JS_NULL;
}

/* exported interface documented in qjs.h */
JSValue nsq_event_handler_set(JSContext *ctx, void *etpriv, dom_string *type,
			      JSValueConst val)
{
	event_target_private_t *priv = etpriv;
	struct nsq_evtype *e = nsq_evtype_get(priv, type);
	JSValue v = JS_IsObject(val) ? JS_DupValue(ctx, val) : JS_NULL;

	if (e == NULL) {
		JS_FreeValue(ctx, v);
		return JS_ThrowOutOfMemory(ctx);
	}
	JS_FreeValue(ctx, e->handler);
	e->handler = v;
	e->handler_set = true;
	if (JS_IsNull(v)) {
		/* deactivate: out of the list until set again */
		if (e->slot != NULL) {
			nsq_evtype_remove(JS_GetRuntime(ctx), e, e->slot);
		}
	} else {
		nsq_evtype_activate_handler(e);
		nsq_evtype_hook(ctx, priv, e);
	}
	return JS_UNDEFINED;
}

/** A content attribute on<type> appeared on el (or on body, for the
 * Window's forwarded handlers when win is set). */
static void nsq_inline_attr(JSContext *ctx, dom_node *el, dom_string *type,
			    bool win)
{
	jsthread *t = nsq_thread(ctx);
	event_target_private_t *priv;
	struct nsq_evtype *e;
	JSValue obj = JS_UNDEFINED;

	if (win) {
		priv = &t->win->parent;
	} else {
		obj = nsq_node(ctx, el);
		priv = nsq_et_priv(obj);
	}
	if (priv != NULL && (e = nsq_evtype_get(priv, type)) != NULL) {
		if (win && e->inline_el != el) {
			if (e->inline_el != NULL) {
				dom_node_unref(e->inline_el);
			}
			e->inline_el = dom_node_ref(el);
		}
		if (!e->handler_set) {
			nsq_evtype_activate_handler(e);
		}
		nsq_evtype_hook(ctx, priv, e);
	}
	JS_FreeValue(ctx, obj);
}

/* ---- running listeners ---- */

static bool nsq_eligible(unsigned int flags, int pass)
{
	switch (pass) {
	case NSQ_PASS_CAPTURE:
		return (flags & NSQ_LF_CAPTURE) != 0;
	case NSQ_PASS_BUBBLE:
		return (flags & NSQ_LF_CAPTURE) == 0;
	default:
		return true;
	}
}

static void nsq_report_listener(JSContext *ctx, dom_string *type,
				bool handler)
{
	char what[64];

	snprintf(what, sizeof(what), "Uncaught error in JS %s%.*s %s",
		 handler ? "on" : "", (int) dom_string_byte_length(type),
		 dom_string_data(type), handler ? "handler" : "listener");
	nsq_report_exception(ctx, what);
}

/**
 * Invoke the listeners of e eligible for pass, with this = current.
 *
 * DOM "inner invoke": the list is cloned first, so a listener added now
 * waits for the next event; one removed now does not run (`removed`);
 * {once} is dropped at its invocation; stopImmediatePropagation() ends it.
 */
static void nsq_invoke(JSContext *ctx, struct nsq_evtype *e, dom_node *node,
		       JSValueConst current, JSValueConst ev,
		       dom_event *evt, int pass)
{
	JSRuntime *rt = JS_GetRuntime(ctx);
	jsheap *heap = nsq_heap(ctx);
	struct nsq_listener *one[8], **snap = one;
	unsigned int n = e->n, i;

	if (n == 0) {
		return;
	}
	if (n > 8) {
		snap = malloc(n * sizeof(*snap));
		if (snap == NULL) {
			return;
		}
	}
	for (i = 0; i < n; i++) {
		snap[i] = e->v[i];
		snap[i]->refs++;
	}

	for (i = 0; i < n; i++) {
		struct nsq_listener *l = snap[i];
		JSValue fn, self, r;
		bool stop = false;

		if (l->removed || !nsq_eligible(l->flags, pass)) {
			continue;
		}
		if (l->flags & NSQ_LF_ONCE) {
			nsq_evtype_remove(rt, e, l);
		}

		if (l->flags & NSQ_LF_HANDLER) {
			fn = nsq_handler_value(ctx, e, node);
			self = JS_DupValue(ctx, current);
		} else if (JS_IsFunction(ctx, l->cb)) {
			fn = JS_DupValue(ctx, l->cb);
			self = JS_DupValue(ctx, current);
		} else {
			/* EventListener object: handleEvent looked up now,
			 * called on the object itself (Outlayer/masonry
			 * bind `addEventListener('resize', this)`). */
			fn = JS_GetPropertyStr(ctx, l->cb, "handleEvent");
			if (JS_IsException(fn)) {
				nsq_report_listener(ctx, e->type, false);
				continue;
			}
			self = JS_DupValue(ctx, l->cb);
		}
		if (!JS_IsFunction(ctx, fn)) {
			JS_FreeValue(ctx, fn);
			JS_FreeValue(ctx, self);
			continue;
		}

		nsq_reset_start_time(heap);
		r = JS_Call(ctx, fn, self, 1, &ev);
		JS_FreeValue(ctx, fn);
		JS_FreeValue(ctx, self);
		if (JS_IsException(r)) {
			/* one listener's exception does not cancel the rest */
			nsq_report_listener(ctx, e->type,
					    (l->flags & NSQ_LF_HANDLER) != 0);
		} else {
			/* `return false` cancels from a handler only; closure
			 * listeners return false freely (translate.google) */
			if ((l->flags & NSQ_LF_HANDLER) &&
			    JS_IsBool(r) && !JS_ToBool(ctx, r)) {
				dom_event_prevent_default(evt);
			}
			JS_FreeValue(ctx, r);
		}
		if (dom_event_is_immediate_propagation_stopped(evt, &stop) ==
				DOM_NO_ERR && stop) {
			break;
		}
	}

	for (i = 0; i < n; i++) {
		nsq_listener_unref(rt, snap[i]);
	}
	if (snap != one) {
		free(snap);
	}
}

/* ---- JSEVENT accounting (F12 dump) ---- */

#define NSK_JSEVENT_TOP 24
static struct {
	char type[24];
	unsigned long long ms;
	unsigned int n;
	unsigned int worst;
} nsk_jsevent_top[NSK_JSEVENT_TOP];
static unsigned long long nsk_jsevent_ms_total;
static unsigned int nsk_jsevent_n;

void nsk_jsevent_reset(void)
{
	memset(nsk_jsevent_top, 0, sizeof(nsk_jsevent_top));
	nsk_jsevent_ms_total = 0;
	nsk_jsevent_n = 0;
}

void nsk_jsevent_dump(void)
{
	char b[120];
	int i;

	snprintf(b, sizeof b, "JSEVENT total ms=%llu n=%u\n",
		 nsk_jsevent_ms_total, nsk_jsevent_n);
	nsk_log(b);
	for (i = 0; i < NSK_JSEVENT_TOP; i++) {
		if (nsk_jsevent_top[i].n == 0) {
			continue;
		}
		snprintf(b, sizeof b,
			 "JSEVENT type=[%s] ms=%llu n=%u worst=%u\n",
			 nsk_jsevent_top[i].type, nsk_jsevent_top[i].ms,
			 nsk_jsevent_top[i].n, nsk_jsevent_top[i].worst);
		nsk_log(b);
	}
}

static void nsk_jsevent_note(const char *type, unsigned int ms)
{
	int i;

	nsk_jsevent_ms_total += ms;
	nsk_jsevent_n++;
	for (i = 0; i < NSK_JSEVENT_TOP; i++) {
		if (nsk_jsevent_top[i].n != 0 &&
		    strncmp(nsk_jsevent_top[i].type, type,
			    sizeof(nsk_jsevent_top[i].type)) != 0) {
			continue;
		}
		snprintf(nsk_jsevent_top[i].type,
			 sizeof(nsk_jsevent_top[i].type), "%s", type);
		nsk_jsevent_top[i].ms += ms;
		nsk_jsevent_top[i].n++;
		if (ms > nsk_jsevent_top[i].worst) {
			nsk_jsevent_top[i].worst = ms;
		}
		return;
	}
	nsk_jsevent_top[NSK_JSEVENT_TOP - 1].ms += ms;
	nsk_jsevent_top[NSK_JSEVENT_TOP - 1].n++;
}

static void nsk_jsevent_slow(dom_event *evt, const char *tname,
			     unsigned int ms)
{
	static int budget = 300;
	dom_event_target *cur = NULL;
	dom_string *cn = NULL, *ccls = NULL;
	dom_node_type nt = DOM_ELEMENT_NODE;
	char b[200];

	if (budget <= 0) {
		return;
	}
	budget--;
	/* which listener: for a delegated handler the current target is
	 * document or <body>, and that is the whole finding */
	if (dom_event_get_current_target(evt, &cur) == DOM_NO_ERR &&
	    cur != NULL) {
		dom_node_get_node_name((dom_node *) cur, &cn);
		if (dom_node_get_node_type((dom_node *) cur, &nt) ==
				DOM_NO_ERR && nt == DOM_ELEMENT_NODE) {
			dom_element_get_attribute((dom_element *) cur,
						  corestring_dom_class, &ccls);
		}
	}
	snprintf(b, sizeof(b), "JSEVENT slow type=[%s] ms=%u on=%s.[%.40s]\n",
		 tname, ms, cn ? dom_string_data(cn) : "(?)",
		 ccls ? dom_string_data(ccls) : "-");
	nsk_log(b);
	if (ccls != NULL) {
		dom_string_unref(ccls);
	}
	if (cn != NULL) {
		dom_string_unref(cn);
	}
	if (cur != NULL) {
		dom_node_unref(cur);
	}
}

/* ---- dispatch from libdom ---- */

static void nsq_trace_handler(dom_string *name, dom_event_target *targ,
			      dom_event_flow_phase phase)
{
	dom_string *tn = NULL, *tcls = NULL;
	dom_node_type nt;
	char b[220];

	if (dom_string_isequal(name, corestring_dom_DOMNodeInserted) ||
	    dom_string_isequal(name, corestring_dom_DOMNodeRemoved) ||
	    dom_string_isequal(name, corestring_dom_DOMAttrModified) ||
	    dom_string_isequal(name,
			       corestring_dom_DOMCharacterDataModified)) {
		return;
	}
	dom_node_get_node_name((dom_node *) targ, &tn);
	if (dom_node_get_node_type((dom_node *) targ, &nt) == DOM_NO_ERR &&
	    nt == DOM_ELEMENT_NODE) {
		dom_element_get_attribute((dom_element *) targ,
					  corestring_dom_class, &tcls);
	}
	snprintf(b, sizeof(b), "NSDBG js-handler %.*s on %s.[%s] phase=%d\n",
		 (int) dom_string_byte_length(name), dom_string_data(name),
		 tn ? dom_string_data(tn) : "(?)",
		 tcls ? dom_string_data(tcls) : "-", (int) phase);
	nsk_log(b);
	if (tcls != NULL) {
		dom_string_unref(tcls);
	}
	if (tn != NULL) {
		dom_string_unref(tn);
	}
}

/**
 * libdom raises DOMNodeInserted/Removed at the Attr node for every
 * attribute it sets, and they bubble to a MutationObserver's listener on
 * <html>. No browser fires them for attributes: 13240 of cnn.com's 29112
 * DOMNodeInserted dispatches were these.
 */
static bool nsq_is_attr_mutation(dom_event *evt, dom_string *type)
{
	dom_event_target *tgt = NULL;
	dom_node_type nt = DOM_ELEMENT_NODE;

	if (!dom_string_isequal(type, corestring_dom_DOMNodeInserted) &&
	    !dom_string_isequal(type, corestring_dom_DOMNodeRemoved)) {
		return false;
	}
	if (dom_event_get_target(evt, &tgt) != DOM_NO_ERR || tgt == NULL) {
		return false;
	}
	dom_node_get_node_type((dom_node *) tgt, &nt);
	dom_node_unref((dom_node *) tgt);
	return nt == DOM_ATTRIBUTE_NODE;
}

static void nsq_dom_dispatch(dom_event *evt, jsthread *t, int pass)
{
	JSContext *ctx = t->ctx;
	uint64_t zt0, ms0 = 0, ms1 = 0;
	int ph;
	dom_string *type = NULL;
	dom_event_target *cur = NULL;
	dom_event_flow_phase phase = DOM_AT_TARGET;
	JSValue ev, obj, prev;
	event_target_private_t *priv;
	struct nsq_evtype *e;
	char tname[24];

	if (t->closed || t->pending_destroy || ctx == NULL) {
		return;
	}
	if (dom_event_get_type(evt, &type) != DOM_NO_ERR || type == NULL) {
		return;
	}
	if (nsq_is_attr_mutation(evt, type)) {
		dom_string_unref(type);
		return;
	}
	if (dom_event_get_current_target(evt, &cur) != DOM_NO_ERR ||
	    cur == NULL) {
		dom_string_unref(type);
		return;
	}
	dom_event_get_event_phase(evt, &phase);
	if (nsk_dom_trace_ever != 0) {
		nsq_trace_handler(type, cur, phase);
	}

	zt0 = nsk_prof_begin();
	ph = nsk_load_enter(NSK_LOAD_JS);
	nsu_getmonotonic_ms(&ms0);
	nsq_enter_thread(t);

	obj = nsq_node(ctx, (dom_node *) cur);
	if (JS_IsException(obj)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
	}
	priv = nsq_et_priv(obj);
	e = priv != NULL ? nsq_evtype_find(priv, type) : NULL;
	if (e != NULL && e->n > 0) {
		ev = nsq_event(ctx, evt);
		if (!JS_IsException(ev)) {
			prev = nsq_window_event_enter(ctx, ev);
			nsq_invoke(ctx, e, (dom_node *) cur, obj, ev, evt,
				   pass);
			nsq_window_event_leave(ctx, prev);
		} else {
			nsq_report_exception(ctx, "event wrapper");
		}
		JS_FreeValue(ctx, ev);
	}
	JS_FreeValue(ctx, obj);

	nsq_leave_thread(t);
	nsu_getmonotonic_ms(&ms1);
	snprintf(tname, sizeof(tname), "%.*s",
		 (int) dom_string_byte_length(type), dom_string_data(type));
	nsk_jsevent_note(tname, (unsigned int) (ms1 - ms0));
	if (ms1 - ms0 >= 100) {
		nsk_jsevent_slow(evt, tname, (unsigned int) (ms1 - ms0));
	}
	nsk_load_leave(ph);
	nsk_prof_end(NSK_PROF_JS, zt0);

	dom_node_unref((dom_node *) cur);
	dom_string_unref(type);
}

/* Non-capture JS listeners (and the handler) run at the target and while
 * bubbling; capture ones while capturing and at the target, first. */
static void nsq_dom_bubble_cb(dom_event *evt, void *pw)
{
	dom_event_flow_phase phase;

	if (dom_event_get_event_phase(evt, &phase) != DOM_NO_ERR ||
	    phase == DOM_CAPTURING_PHASE) {
		return;
	}
	nsq_dom_dispatch(evt, pw, NSQ_PASS_BUBBLE);
}

static void nsq_dom_capture_cb(dom_event *evt, void *pw)
{
	dom_event_flow_phase phase;

	if (dom_event_get_event_phase(evt, &phase) != DOM_NO_ERR ||
	    phase == DOM_BUBBLING_PHASE) {
		return;
	}
	nsq_dom_dispatch(evt, pw, NSQ_PASS_CAPTURE);
}

/* ---- dispatch to a target that is not a node ---- */

/* exported interface documented in qjs.h */
void nsq_fire_listeners(JSContext *ctx, JSValueConst target,
			JSValueConst ev, int pass)
{
	jsthread *t = nsq_thread(ctx);
	event_target_private_t *priv = nsq_et_priv(target);
	event_private_t *epriv = nsq_unwrap(ev, NSQ_CLASS_EVENT);
	struct nsq_evtype *e;
	struct nsq_evpass p;
	dom_string *type = NULL;
	JSValue prev;

	if (priv == NULL || epriv == NULL || epriv->evt == NULL) {
		return;
	}
	if (dom_event_get_type(epriv->evt, &type) != DOM_NO_ERR ||
	    type == NULL) {
		return;
	}
	e = nsq_evtype_find(priv, type);
	dom_string_unref(type);
	if (e == NULL || e->n == 0) {
		return;
	}
	nsq_evpass_push(t, &p, epriv->evt,
			pass == NSQ_PASS_ALL ? target : JS_UNDEFINED, target);
	prev = nsq_window_event_enter(ctx, ev);
	nsq_invoke(ctx, e, NULL, target, ev, epriv->evt, pass);
	nsq_window_event_leave(ctx, prev);
	nsq_evpass_pop(t, &p);
}

/* exported interface documented in qjs.h */
bool nsq_dispatch_to_object(JSContext *ctx, JSValueConst target,
			    JSValueConst ev)
{
	event_private_t *epriv = nsq_unwrap(ev, NSQ_CLASS_EVENT);
	bool prevented = false;

	nsq_fire_listeners(ctx, target, ev, NSQ_PASS_ALL);
	if (epriv != NULL && epriv->evt != NULL &&
	    dom_event_is_default_prevented(epriv->evt, &prevented) !=
			DOM_NO_ERR) {
		prevented = false;
	}
	return !prevented;
}

/* ---- EventTarget methods ---- */

struct nsq_ael_options {
	unsigned int flags;
	JSValue signal;		/**< owned, or undefined */
};

static int nsq_ael_options(JSContext *ctx, int argc, JSValueConst *argv,
			   bool full, struct nsq_ael_options *o)
{
	JSValueConst opt = argc > 2 ? argv[2] : JS_UNDEFINED;
	JSValue v;
	int b;

	o->flags = 0;
	o->signal = JS_UNDEFINED;
	if (!JS_IsObject(opt)) {
		b = JS_ToBool(ctx, opt);
		if (b < 0) {
			return -1;
		}
		o->flags = b ? NSQ_LF_CAPTURE : 0;
		return 0;
	}
#define NSQ_OPT(name, flag)						\
	v = JS_GetPropertyStr(ctx, opt, name);				\
	if (JS_IsException(v)) return -1;				\
	b = JS_ToBool(ctx, v);						\
	JS_FreeValue(ctx, v);						\
	if (b < 0) return -1;						\
	if (b) o->flags |= flag;
	NSQ_OPT("capture", NSQ_LF_CAPTURE);
	if (!full) {
		return 0;
	}
	NSQ_OPT("once", NSQ_LF_ONCE);
	NSQ_OPT("passive", NSQ_LF_PASSIVE);
#undef NSQ_OPT
	v = JS_GetPropertyStr(ctx, opt, "signal");
	if (JS_IsException(v)) {
		return -1;
	}
	if (JS_IsObject(v)) {
		o->signal = v;
	} else if (!JS_IsUndefined(v) && !JS_IsNull(v)) {
		JS_FreeValue(ctx, v);
		JS_ThrowTypeError(ctx, "addEventListener: signal is not an "
				  "AbortSignal");
		return -1;
	}
	return 0;
}

static struct nsq_listener *nsq_listener_find(struct nsq_evtype *e,
					      JSValueConst cb, unsigned capture)
{
	unsigned int i;

	for (i = 0; i < e->n; i++) {
		struct nsq_listener *l = e->v[i];
		if (!(l->flags & NSQ_LF_HANDLER) &&
		    (l->flags & NSQ_LF_CAPTURE) == capture &&
		    JS_VALUE_GET_PTR(l->cb) == JS_VALUE_GET_PTR(cb)) {
			return l;
		}
	}
	return NULL;
}

/* The abort algorithm a {signal} listener gets: remove it again.
 * data: target, type, callback, capture */
static JSValue nsq_ael_abort(JSContext *ctx, JSValueConst this_val, int argc,
			     JSValueConst *argv, int magic, JSValue *data)
{
	event_target_private_t *priv = nsq_et_priv(data[0]);
	dom_string *type = NULL;
	struct nsq_evtype *e;
	struct nsq_listener *l;
	int capture = JS_ToBool(ctx, data[3]);

	(void) this_val; (void) argc; (void) argv; (void) magic;
	if (priv == NULL || nsq_to_dom_string(ctx, data[1], &type) < 0) {
		return JS_UNDEFINED;
	}
	e = nsq_evtype_find(priv, type);
	dom_string_unref(type);
	if (e != NULL &&
	    (l = nsq_listener_find(e, data[2],
				   capture > 0 ? NSQ_LF_CAPTURE : 0)) != NULL) {
		nsq_evtype_remove(JS_GetRuntime(ctx), e, l);
	}
	return JS_UNDEFINED;
}

/* exported interface documented in qjs.h */
JSValue nsq_add_event_listener(JSContext *ctx, JSValueConst this_val,
			       void *etpriv, int argc, JSValueConst *argv)
{
	event_target_private_t *priv = etpriv;
	struct nsq_ael_options o;
	struct nsq_evtype *e;
	struct nsq_listener *l;
	dom_string *type = NULL;
	JSValueConst cb;

	if (argc < 2) {
		return nsq_throw_argc(ctx, "EventTarget", "addEventListener",
				      2, argc);
	}
	cb = argv[1];
	if (!JS_IsObject(cb)) {
		if (JS_IsNull(cb) || JS_IsUndefined(cb)) {
			return JS_UNDEFINED;
		}
		return JS_ThrowTypeError(ctx, "addEventListener: parameter 2 "
					 "is not an object");
	}
	if (nsq_to_dom_string_interned(ctx, argv[0], &type) < 0) {
		return JS_EXCEPTION;
	}
	if (nsq_ael_options(ctx, argc, argv, true, &o) < 0) {
		dom_string_unref(type);
		return JS_EXCEPTION;
	}
	if (JS_IsObject(o.signal)) {
		JSValue ab = JS_GetPropertyStr(ctx, o.signal, "aborted");
		int aborted = JS_ToBool(ctx, ab);
		JS_FreeValue(ctx, ab);
		if (aborted != 0) {
			JS_FreeValue(ctx, o.signal);
			dom_string_unref(type);
			return aborted < 0 ? JS_EXCEPTION : JS_UNDEFINED;
		}
	}

	e = nsq_evtype_get(priv, type);
	if (e == NULL) {
		JS_FreeValue(ctx, o.signal);
		dom_string_unref(type);
		return JS_ThrowOutOfMemory(ctx);
	}
	if (nsq_listener_find(e, cb, o.flags & NSQ_LF_CAPTURE) == NULL) {
		l = calloc(1, sizeof(*l));
		if (l == NULL || !nsq_evtype_append(e, l)) {
			free(l);
			JS_FreeValue(ctx, o.signal);
			dom_string_unref(type);
			return JS_ThrowOutOfMemory(ctx);
		}
		l->refs = 1;
		l->flags = o.flags;
		l->cb = JS_DupValue(ctx, cb);
		nsq_evtype_hook(ctx, priv, e);

		if (JS_IsObject(o.signal)) {
			JSValue data[4], fn, args[2], r;
			data[0] = (JSValue) this_val;
			data[1] = argv[0];
			data[2] = (JSValue) cb;
			data[3] = JS_NewBool(ctx, o.flags & NSQ_LF_CAPTURE);
			fn = JS_NewCFunctionData(ctx, nsq_ael_abort, 0, 0, 4,
						 data);
			args[0] = JS_NewString(ctx, "abort");
			args[1] = fn;
			r = nsq_call_method(ctx, o.signal, "addEventListener",
					    2, (JSValueConst *) args);
			JS_FreeValue(ctx, r);
			JS_FreeValue(ctx, args[0]);
			JS_FreeValue(ctx, fn);
		}
	}
	JS_FreeValue(ctx, o.signal);
	dom_string_unref(type);
	return JS_UNDEFINED;
}

/* exported interface documented in qjs.h */
JSValue nsq_remove_event_listener(JSContext *ctx, void *etpriv, int argc,
				  JSValueConst *argv)
{
	event_target_private_t *priv = etpriv;
	struct nsq_ael_options o;
	struct nsq_evtype *e;
	struct nsq_listener *l;
	dom_string *type = NULL;

	if (argc < 2) {
		return nsq_throw_argc(ctx, "EventTarget",
				      "removeEventListener", 2, argc);
	}
	if (!JS_IsObject(argv[1])) {
		return JS_UNDEFINED;
	}
	if (nsq_to_dom_string(ctx, argv[0], &type) < 0) {
		return JS_EXCEPTION;
	}
	if (nsq_ael_options(ctx, argc, argv, false, &o) < 0) {
		dom_string_unref(type);
		return JS_EXCEPTION;
	}
	e = nsq_evtype_find(priv, type);
	dom_string_unref(type);
	if (e != NULL &&
	    (l = nsq_listener_find(e, argv[1],
				   o.flags & NSQ_LF_CAPTURE)) != NULL) {
		nsq_evtype_remove(JS_GetRuntime(ctx), e, l);
	}
	return JS_UNDEFINED;
}

/* exported interface documented in qjs.h */
JSValue nsq_dispatch_event(JSContext *ctx, JSValueConst this_val,
			   void *etpriv, JSValueConst evv)
{
	event_target_private_t *priv = etpriv;
	event_private_t *epriv = nsq_unwrap(evv, NSQ_CLASS_EVENT);
	dom_event *evt;
	bool flag = false, success = false;
	dom_string *type = NULL;

	if (epriv == NULL || epriv->evt == NULL) {
		return JS_ThrowTypeError(ctx, "dispatchEvent: parameter 1 is "
					 "not of type 'Event'");
	}
	evt = epriv->evt;
	if (dom_event_in_dispatch(evt, &flag) == DOM_NO_ERR && flag) {
		return nsq_throw_dom_named(ctx, "InvalidStateError",
					   "The event is already being "
					   "dispatched.");
	}
	if (dom_event_is_initialised(evt, &flag) != DOM_NO_ERR || !flag) {
		return nsq_throw_dom_named(ctx, "InvalidStateError",
					   "The event is not initialized.");
	}
	dom_event_set_is_trusted(evt, false);

	if (!priv->is_node) {
		/* the Window, an XHR, a WebSocket...: no tree, so no phases;
		 * listeners see target == currentTarget == this */
		return JS_NewBool(ctx, nsq_dispatch_to_object(ctx, this_val,
							      evv));
	}

	if (dom_event_target_dispatch_event(((node_private_t *) priv)->node,
					    evt, &success) != DOM_NO_ERR) {
		return JS_UNDEFINED;
	}
	/* The target's activation behaviour runs when the event was not
	 * canceled (DOM 2.9 step 14), whoever dispatched it: photopea's
	 * File > Open clicks its hidden file input with a hand-built event. */
	if (success && dom_event_get_type(evt, &type) == DOM_NO_ERR &&
	    type != NULL) {
		if (dom_string_isequal(type, corestring_dom_click) &&
		    nsk_click_default_action(((node_private_t *) priv)->node)) {
			/* the picker held the UI; not a runaway script */
			nsq_restart_timeout(ctx);
		}
		dom_string_unref(type);
	}
	return JS_NewBool(ctx, success);
}

/* ---- the Window ---- */

static JSValue nsq_global_target(JSContext *ctx)
{
	return JS_GetGlobalObject(ctx);
}

/* exported interface documented in js.h */
bool js_fire_window_dom_event(jsthread *thread, struct dom_event *evt)
{
	JSContext *ctx;
	JSValue ev, g;

	if (thread == NULL || evt == NULL || thread->closed) {
		return false;
	}
	ctx = thread->ctx;
	nsq_enter_thread(thread);
	ev = nsq_event(ctx, evt);
	if (!JS_IsException(ev)) {
		g = nsq_global_target(ctx);
		nsq_fire_listeners(ctx, g, ev, NSQ_PASS_ALL);
		JS_FreeValue(ctx, g);
	}
	JS_FreeValue(ctx, ev);
	nsq_leave_thread(thread);
	return true;
}

/* exported interface documented in js.h */
bool js_fire_window_dom_event_phase(jsthread *thread, struct dom_event *evt,
				    struct dom_node *doc, bool capture)
{
	dom_string *type = NULL;
	dom_event_target *target = NULL;
	JSContext *ctx;
	JSValue ev, g;
	bool flag = false;

	if (thread == NULL || evt == NULL || thread->closed) {
		return false;
	}
	if (dom_event_get_type(evt, &type) != DOM_NO_ERR || type == NULL) {
		return false;
	}
	/* DOM "get the parent": a Document's parent for a load event is
	 * null, so the Window never sees the load of an <img> or <link>
	 * (web-vitals doubled its listeners per stylesheet through that) */
	if (!nsq_window_type_noted(type) ||
	    dom_string_isequal(type, corestring_dom_load)) {
		dom_string_unref(type);
		return false;
	}
	dom_string_unref(type);
	if (!capture) {
		if (dom_event_get_bubbles(evt, &flag) != DOM_NO_ERR || !flag) {
			return false;
		}
		if (dom_event_is_propagation_stopped(evt, &flag) !=
				DOM_NO_ERR || flag) {
			return false;
		}
	}
	/* only a target in the document has the Window on its path */
	if (dom_event_get_target(evt, &target) != DOM_NO_ERR ||
	    target == NULL) {
		return false;
	}
	flag = ((dom_node *) target == doc) ||
		html_shadow_connected((dom_node *) target);
	dom_node_unref((dom_node *) target);
	if (!flag) {
		return false;
	}

	ctx = thread->ctx;
	nsq_enter_thread(thread);
	ev = nsq_event(ctx, evt);
	if (!JS_IsException(ev)) {
		/* a phase pass: target stays the node, only currentTarget
		 * is the Window */
		g = nsq_global_target(ctx);
		nsq_fire_listeners(ctx, g, ev, capture ? NSQ_PASS_CAPTURE :
						 NSQ_PASS_BUBBLE);
		JS_FreeValue(ctx, g);
	}
	JS_FreeValue(ctx, ev);
	nsq_leave_thread(thread);
	return true;
}

/* exported interface documented in js.h */
bool js_fire_window_event(jsthread *thread, const char *type,
			  const char *state_json)
{
	dom_string *type_str;
	dom_event *evt;
	JSContext *ctx;
	JSValue ev, g;

	if (thread == NULL || thread->closed) {
		return false;
	}
	/* a dom_event backs the object so Event's accessors work on it; it
	 * is never dispatched through libdom (the Window is not a node) */
	if (dom_string_create((const uint8_t *) type, strlen(type),
			      &type_str) != DOM_NO_ERR) {
		return false;
	}
	if (dom_event_create(&evt) != DOM_NO_ERR) {
		dom_string_unref(type_str);
		return false;
	}
	if (dom_event_init(evt, type_str, false, false) != DOM_NO_ERR) {
		dom_string_unref(type_str);
		dom_event_unref(evt);
		return false;
	}
	dom_string_unref(type_str);

	ctx = thread->ctx;
	nsq_enter_thread(thread);
	ev = nsq_event(ctx, evt);
	if (JS_IsException(ev)) {
		nsq_report_exception(ctx, "window event");
		goto out;
	}
	if (strcmp(type, "hashchange") == 0) {
		/* {"oldURL":...,"newURL":...}: a router that navigates on the
		 * difference sees nothing without them */
		if (state_json != NULL) {
			JSValue urls = JS_ParseJSON(ctx, state_json,
						    strlen(state_json),
						    "hashchange");
			if (JS_IsException(urls)) {
				JS_FreeValue(ctx, JS_GetException(ctx));
			} else {
				JS_DefinePropertyValueStr(ctx, ev, "oldURL",
					JS_GetPropertyStr(ctx, urls, "oldURL"),
					JS_PROP_C_W_E);
				JS_DefinePropertyValueStr(ctx, ev, "newURL",
					JS_GetPropertyStr(ctx, urls, "newURL"),
					JS_PROP_C_W_E);
			}
			JS_FreeValue(ctx, urls);
		}
	} else if (state_json != NULL || strcmp(type, "popstate") == 0) {
		/* the state; null when there is none or it does not parse */
		JSValue st = JS_NULL;
		if (state_json != NULL) {
			st = JS_ParseJSON(ctx, state_json, strlen(state_json),
					  "state");
			if (JS_IsException(st)) {
				JS_FreeValue(ctx, JS_GetException(ctx));
				st = JS_NULL;
			}
		}
		JS_DefinePropertyValueStr(ctx, ev, "state", st, JS_PROP_C_W_E);
	}
	g = nsq_global_target(ctx);
	nsq_fire_listeners(ctx, g, ev, NSQ_PASS_ALL);
	JS_FreeValue(ctx, g);
out:
	JS_FreeValue(ctx, ev);
	nsq_ptrmap_del(ctx, &thread->events, evt);
	nsq_leave_thread(thread);
	dom_event_unref(evt);
	return true;
}

/* exported interface documented in js.h
 *
 * <body onload> is the Window's load handler (registered as such by
 * js_handle_new_element), and js_fire_window_event() runs it with the rest
 * of the Window's load listeners. Nothing is left for this to do. */
bool js_fire_event(jsthread *thread, const char *type,
		   struct dom_document *doc, struct dom_node *target)
{
	(void) thread; (void) type; (void) doc; (void) target;
	return true;
}

/* ---- inline handlers from the parser and from setAttribute ---- */

/* dom_string_isequal, not ==: every interned dom_string is its own wrapper,
 * so pointers never match and <body onload> never reached the Window. */
static bool nsq_body_forwarded(dom_string *name)
{
	return dom_string_isequal(name, corestring_dom_onblur) ||
		dom_string_isequal(name, corestring_dom_onerror) ||
		dom_string_isequal(name, corestring_dom_onfocus) ||
		dom_string_isequal(name, corestring_dom_onload) ||
		dom_string_isequal(name, corestring_dom_onresize) ||
		dom_string_isequal(name, corestring_dom_onscroll);
}

static bool nsq_is_body(dom_node *node)
{
	dom_string *nodename = NULL;
	bool is_body;

	if (dom_node_get_node_name(node, &nodename) != DOM_NO_ERR) {
		return false;
	}
	is_body = dom_string_caseless_isequal(nodename, corestring_dom_BODY);
	dom_string_unref(nodename);
	return is_body;
}

/** `on` + event name; `on-click` is Polymer's binding syntax, not one. */
static bool nsq_is_on_attr(dom_string *name)
{
	const uint8_t *d = (const uint8_t *) dom_string_data(name);

	return dom_string_byte_length(name) > 2 &&
		d[0] == 'o' && d[1] == 'n' && d[2] != '-';
}

static void nsq_on_attr(JSContext *ctx, dom_node *node, dom_string *name,
			bool body)
{
	dom_string *sub = NULL;

	if (dom_string_substr(name, 2, dom_string_length(name), &sub) !=
			DOM_NO_ERR) {
		return;
	}
	nsq_inline_attr(ctx, node, sub, body && nsq_body_forwarded(name));
	dom_string_unref(sub);
}

/* exported interface documented in js.h */
void js_handle_element_attribute(jsthread *thread, struct dom_element *node,
				 struct dom_string *name)
{
	if (thread == NULL || node == NULL || name == NULL ||
	    thread->closed || !nsq_is_on_attr(name)) {
		return;
	}
	nsq_enter_thread(thread);
	nsq_on_attr(thread->ctx, (dom_node *) node, name,
		    nsq_body_forwarded(name) && nsq_is_body((dom_node *) node));
	nsq_leave_thread(thread);
}

/* exported interface documented in js.h */
/* exported interface documented in js.h */
bool js_input_pattern_mismatch(jsthread *thread, struct dom_node *node)
{
	bool bad;

	if (thread == NULL || thread->closed || node == NULL) {
		return false;
	}
	/* Called from CSS selection, which can be running inside a layout a
	 * script started. Nothing here queues a job -- it compiles a RegExp
	 * and runs `test` -- but the queue may already hold callbacks, and
	 * draining those here would re-enter layout. */
	thread->no_jobs++;
	nsq_enter_thread(thread);
	bad = nsk_pattern_mismatch(thread->ctx, node);
	nsq_leave_thread(thread);
	thread->no_jobs--;
	return bad;
}

void js_handle_new_element(jsthread *thread, struct dom_element *node)
{
	dom_namednodemap *map = NULL;
	dom_ulong idx, siz = 0;
	bool is_body, entered = false;

	if (thread == NULL || node == NULL || thread->closed) {
		return;
	}
	if (dom_node_get_attributes(node, &map) != DOM_NO_ERR || map == NULL) {
		return;
	}
	if (dom_namednodemap_get_length(map, &siz) != DOM_NO_ERR || siz == 0) {
		dom_namednodemap_unref(map);
		return;
	}
	is_body = nsq_is_body((dom_node *) node);
	/* entered lazily: most elements carry no on* attribute */
	for (idx = 0; idx < siz; idx++) {
		dom_attr *attr = NULL;
		dom_string *key = NULL;

		if (dom_namednodemap_item(map, idx, &attr) !=
				DOM_NO_ERR || attr == NULL) {
			break;
		}
		if (dom_attr_get_name(attr, &key) == DOM_NO_ERR &&
		    key != NULL && nsq_is_on_attr(key)) {
			if (!entered) {
				nsq_enter_thread(thread);
				entered = true;
			}
			nsq_on_attr(thread->ctx, (dom_node *) node, key,
				    is_body);
		}
		if (key != NULL) {
			dom_string_unref(key);
		}
		dom_node_unref(attr);
	}
	dom_namednodemap_unref(map);
	if (entered) {
		nsq_leave_thread(thread);
	}
}

/* ---- realm teardown ---- */

/* exported interface documented in qjs_internal.h
 *
 * The libdom listeners carry the thread as their pw: take them off every
 * node before the thread goes, even from wrappers that something else
 * keeps alive past it. */
void nsq_events_realm_teardown(jsthread *t)
{
	unsigned int i;

	for (i = 0; i < t->nodes.size; i++) {
		struct nsq_ptr_slot *s = &t->nodes.slots[i];
		event_target_private_t *priv;

		if (s->key == NULL || s->key == NSQ_PTR_TOMB) {
			continue;
		}
		priv = nsq_et_priv(s->obj);
		if (priv != NULL) {
			nsq_evtypes_detach(priv->evtypes,
					   (struct dom_node *) s->key);
		}
	}
}
