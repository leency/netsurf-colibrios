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
 * Native QuickJS bindings: what generated code and .bnd bodies call.
 *
 * Ownership follows QuickJS: every function returning JSValue returns a new
 * reference, every JSValueConst argument is borrowed. See DESIGN.md.
 */

#ifndef NETSURF_JAVASCRIPT_QUICKJS_QJS_H
#define NETSURF_JAVASCRIPT_QUICKJS_QJS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "quickjs.h"
#include <dom/dom.h>
#include <libwapcaplet/libwapcaplet.h>

#include "javascript/js.h"
#include "kolibrios/kolibri_debug.h"

struct browser_window;
struct html_content;
struct content;

/* Generated tables (binding.h): enum nsq_class, nsq_classes[], nsq_class_id[].
 * Classes the core adds on top of the generated ones follow NSQ_CLASS__COUNT
 * in the same id space. */
#include "quickjs/binding.h"

enum nsq_xclass {
	NSQ_XCLASS_SVG_ELEMENT = NSQ_CLASS__COUNT, /**< Element, SVG namespace */
	NSQ_XCLASS_WINDOW_PROPERTIES,	/**< the window's named properties */
	NSQ_XCLASS_DOCUMENT_NAMED,	/**< the document's named properties */
	NSQ_XCLASS__END
};
#define NSQ_ALL_CLASSES NSQ_XCLASS__END

extern JSClassID nsq_xclass_id[NSQ_XCLASS__END - NSQ_CLASS__COUNT];

/** null or undefined */
static inline bool nsq_is_nullish(JSValueConst v)
{
	return JS_IsNull(v) || JS_IsUndefined(v);
}

/**
 * A C string of a JS value that frees itself when it goes out of scope:
 *
 *	NSQ_CSTR(name) = nsq_cstr(ctx, argv[0]);
 *	if (name.s == NULL) return JS_EXCEPTION;
 *
 * Bodies with several early returns cannot leak it that way.
 */
typedef struct nsq_cstr {
	JSContext *ctx;
	const char *s;
	size_t len;
} nsq_cstr;

static inline nsq_cstr nsq_cstr_of(JSContext *ctx, JSValueConst v)
{
	nsq_cstr c;

	c.ctx = ctx;
	c.len = 0;
	c.s = JS_ToCStringLen(ctx, &c.len, v);
	return c;
}

static inline void nsq_cstr_free(nsq_cstr *c)
{
	if (c->s != NULL) {
		JS_FreeCString(c->ctx, c->s);
		c->s = NULL;
	}
}

#define NSQ_CSTR(var) __attribute__((cleanup(nsq_cstr_free))) nsq_cstr var
#define nsq_cstr(ctx, v) nsq_cstr_of((ctx), (v))

/** element.dataset: the DOMStringMap memoised in *slot (HTMLElement and
 * SVGElement share it, HTMLOrSVGElement). */
JSValue nsq_dataset(JSContext *ctx, JSValue *slot, struct dom_node *node);

/** A promise already settled: resolved with v (taken), or rejected with a
 * DOMException of the given name. */
JSValue nsq_promise_resolved(JSContext *ctx, JSValue v);
JSValue nsq_promise_rejected_dom(JSContext *ctx, const char *name,
				 const char *msg);

/* ---- realm and heap ---- */

/** The document (realm) a context runs. Never NULL for a page context. */
jsthread *nsq_thread(JSContext *ctx);
/** The window heap a context belongs to. */
jsheap *nsq_heap(JSContext *ctx);
/** The browser_window / html_content the realm was made for. */
struct browser_window *nsq_owner_bw(JSContext *ctx);
struct html_content *nsq_owner_doc(JSContext *ctx);
/** The context of a thread (for code holding only the jsthread). */
JSContext *nsq_thread_ctx(jsthread *thread);

/** Enter/leave a thread around a call from C into script; nests. */
void nsq_enter(JSContext *ctx);
void nsq_leave(JSContext *ctx);

/**
 * Cancel callbacks a binding armed, run when its thread goes (or the heap,
 * for threads that never closed). fn must not run script.
 */
void nsq_register_cleanup(JSContext *ctx, void (*fn)(void *pw), void *pw);
/* Takes the runtime, so a finaliser can call it: a realm's context may be
 * gone before its objects are collected. Not finding the entry is fine. */
void nsq_unregister_cleanup(JSRuntime *rt, void (*fn)(void *pw), void *pw);

/** Restart the runaway-script budget (after a modal wait, say). */
void nsq_restart_timeout(JSContext *ctx);

/* ---- classes ---- */

/** Private data of v if it is an instance of klass (or a subclass), else NULL. */
void *nsq_unwrap(JSValueConst v, int klass);
/** Whether v is an instance of klass or a subclass. */
bool nsq_is(JSValueConst v, int klass);
/** nsq_unwrap for `this`; NULL means the caller throws Illegal invocation. */
void *nsq_this(JSContext *ctx, JSValueConst this_val, int klass);
/** Window private of a receiver that is a global (or undefined: this realm). */
void *nsq_global_this(JSContext *ctx, JSValueConst this_val);
/** This realm's prototype for klass (new reference). */
JSValue nsq_proto(JSContext *ctx, int klass);
/** An object of klass whose prototype comes from new_target (subclassing). */
JSValue nsq_new_from_target(JSContext *ctx, JSValueConst new_target, int klass);

JSValue nsq_throw_illegal_invocation(JSContext *ctx);
JSValue nsq_throw_argc(JSContext *ctx, const char *iface, const char *op,
		       int need, int have);
/** A DOMException for a libdom error; returns JS_EXCEPTION. */
JSValue nsq_throw_dom(JSContext *ctx, dom_exception err, const char *what);
/** A DOMException by name ("NotSupportedError"...); returns JS_EXCEPTION. */
JSValue nsq_throw_dom_named(JSContext *ctx, const char *name, const char *msg);

/* ---- nodes ---- */

/** The one wrapper of node in this realm (null for NULL). */
JSValue nsq_node(JSContext *ctx, struct dom_node *node);
/** The libdom node behind a wrapper, or NULL (borrowed). */
struct dom_node *nsq_to_node(JSValueConst v);
/** nsq_node() of a node the caller holds a reference to, which this
 * drops; NULL is null. */
JSValue nsq_node_take(JSContext *ctx, struct dom_node *node);
/** A required Node argument: its node, or NULL with WebIDL's TypeError
 * pending (parameter n of iface.op). */
struct dom_node *nsq_arg_node(JSContext *ctx, JSValueConst v,
			      const char *iface, const char *op, int n);
/** Upgrade the custom elements in a new subtree (clone, import). */
void nsq_ce_created_tree(JSContext *ctx, struct dom_node *root);
/** Drop the realm's memo of node's wrapper (node is going away). */
void nsq_node_forget(JSContext *ctx, struct dom_node *node);
/** The CSSStyleSheet speaking for a <style>/<link> element. */
JSValue nsq_stylesheet(JSContext *ctx, struct dom_node *node);
/** Upgrade el if its name is a defined custom element; opts is
 * createElement()'s options bag (undefined for none). */
void nsq_ce_created(JSContext *ctx, JSValueConst el, JSValueConst opts);
/** The global of thread's realm when it shares ctx's heap and is open,
 * else undefined. */
JSValue nsq_thread_global(JSContext *ctx, jsthread *thread);
/** node's wrapper in another realm on this runtime (frameElement);
 * null when thread is gone, closed, or on another runtime */
JSValue nsq_node_in(JSContext *ctx, jsthread *thread, struct dom_node *node);
/* ---- other windows (qjs_window.c) ---- */

/** The Window a script sees for bw: its own global, a same-heap frame's
 * real global, else the realm's one stand-in for it (null for NULL). */
JSValue nsq_window_proxy(JSContext *ctx, struct browser_window *bw);

struct html_content;

/**
 * The frames of a window's document, in document order: what window.length
 * counts and frames[i] indexes. doc is the window's own document; NULL asks
 * bw for the one its scripts run in. Returns the index-th frame's browsing
 * context (NULL past the end, or for index < 0) and sets *count.
 */
struct browser_window *nsq_doc_frame(struct browser_window *bw,
				     struct html_content *doc, int index,
				     int *count);
/** postMessage(message, targetOrigin|options, transfer) to target. */
JSValue nsq_post_message(JSContext *ctx, struct browser_window *target,
			 int argc, JSValueConst *argv);
/** __nsPortSend(link, toHome, message, transfer). */
JSValue nsq_port_send(JSContext *ctx, int argc, JSValueConst *argv);
/** __nsWorkerSpawn(init, source) / __nsWorkerPost(id, envelope, tag). */
JSValue nsq_worker_spawn(JSContext *ctx, int argc, JSValueConst *argv);
JSValue nsq_worker_post(JSContext *ctx, int argc, JSValueConst *argv);

/** The text an input/textarea select() offers execCommand('copy');
 * NULL clears it. */
void nsq_set_clip_selection(JSContext *ctx, const char *s, size_t len);
const char *nsq_clip_selection(JSContext *ctx, size_t *len);

/* ---- strings ---- */

/** A JS string from a dom_string (borrowed); "" for NULL. */
JSValue nsq_dom_string(JSContext *ctx, dom_string *s);
/** As above but null for NULL. */
JSValue nsq_dom_string_or_null(JSContext *ctx, dom_string *s);
/** As above, consuming the reference on s. */
JSValue nsq_dom_string_take(JSContext *ctx, dom_string *s, bool nullable);
JSValue nsq_lwc_string(JSContext *ctx, lwc_string *s);
/** ToString(v) into a new dom_string; -1 with an exception pending. */
int nsq_to_dom_string(JSContext *ctx, JSValueConst v, dom_string **out);
/** As above, interned (tokens, names compared often). */
int nsq_to_dom_string_interned(JSContext *ctx, JSValueConst v, dom_string **out);
/** As above, null becomes "" ([LegacyNullToEmptyString]). */
int nsq_to_dom_string_null_empty(JSContext *ctx, JSValueConst v, dom_string **out);
/** As above, null/undefined become NULL. */
int nsq_to_dom_string_nullable(JSContext *ctx, JSValueConst v, dom_string **out);

/* ---- bytes ---- */

/** The bytes of an ArrayBuffer, typed array or DataView (borrowed), or NULL
 * for anything else; never throws. */
uint8_t *nsq_bytes(JSContext *ctx, JSValueConst v, size_t *len);

/* ---- calls ---- */

/**
 * Call fn from C with the timeout, job queue and error reporting a page
 * expects. Returns the result, or JS_EXCEPTION after reporting the error.
 */
JSValue nsq_call(JSContext *ctx, JSValueConst fn, JSValueConst this_val,
		 int argc, JSValueConst *argv);
/** nsq_call of a method looked up by name on obj. */
JSValue nsq_call_method(JSContext *ctx, JSValueConst obj, const char *name,
			int argc, JSValueConst *argv);
/** Log the pending exception with its stack, and clear it. */
void nsq_report_exception(JSContext *ctx, const char *what);
/**
 * Test value against a pattern with the realm's own RegExp (not whatever a
 * page left on the global): 1 match, 0 no match, -1 the pattern does not
 * compile (no exception is left pending).
 */
int nsq_regexp_test(JSContext *ctx, const char *pattern, const char *flags,
		    const char *value);
/** A function out of generics.js (NetSurf.<name>), or undefined. */
JSValue nsq_generic(JSContext *ctx, const char *name);

/* ---- events ---- */

/* Listener flags (addEventListener options; HANDLER marks the on<type>
 * handler's place in the list). */
#define NSQ_LF_CAPTURE	1u
#define NSQ_LF_PASSIVE	2u
#define NSQ_LF_ONCE	4u
#define NSQ_LF_HANDLER	8u

/** Per-type listener lists of an EventTarget (qjs_events.c). */
struct nsq_evtype;
/** Take this target's libdom listeners off node (Node fini). */
void nsq_evtypes_detach(struct nsq_evtype *list, struct dom_node *node);
/** Free the lists (EventTarget fini). */
void nsq_evtypes_free(JSRuntime *rt, struct nsq_evtype **list);
/** Mark the JS values the lists hold (EventTarget gcmark). */
void nsq_evtypes_mark(JSRuntime *rt, struct nsq_evtype *list,
		      JS_MarkFunc *mark_func);

/** The wrapper of a libdom event in this realm. */
JSValue nsq_event(JSContext *ctx, struct dom_event *evt);

/** The same, made as interface `klass` if it has no wrapper yet (-1: the
 * class nsq_event() would pick). */
JSValue nsq_event_as(JSContext *ctx, struct dom_event *evt, int klass);
/** Give a new event its own isTrusted accessor ([LegacyUnforgeable]). */
void nsq_event_own_is_trusted(JSContext *ctx, JSValueConst obj);
/** Event.target (current false) or currentTarget (true), as a script
 * sees them: retargeted, and the Window/XHR/... when not on a tree. */
JSValue nsq_event_target_value(JSContext *ctx, struct dom_event *evt,
			       bool current);

/* EventTarget: priv is the event_target_private_t of this_val. */
JSValue nsq_add_event_listener(JSContext *ctx, JSValueConst this_val,
			       void *priv, int argc, JSValueConst *argv);
JSValue nsq_remove_event_listener(JSContext *ctx, void *priv, int argc,
				  JSValueConst *argv);
JSValue nsq_dispatch_event(JSContext *ctx, JSValueConst this_val,
			   void *priv, JSValueConst ev);
/** on<type> handler IDL attribute read/write. */
JSValue nsq_event_handler_get(JSContext *ctx, void *priv, dom_string *type);
JSValue nsq_event_handler_set(JSContext *ctx, void *priv, dom_string *type,
			      JSValueConst val);
/** Dispatch ev to a target that is not a node (Window, XHR, WebSocket):
 * all its listeners, target == currentTarget == target.
 * \return false if a listener canceled it */
bool nsq_dispatch_to_object(JSContext *ctx, JSValueConst target,
			    JSValueConst ev);
/** Make sure libdom calls back into JS for type on ele (NULL: Window). */
void nsq_register_event_listener_for(JSContext *ctx, struct dom_element *ele,
				     dom_string *type, bool capture);

/* ---- page timers (Window.bnd) ----
 *
 * NSQ_TIMER_FOREIGN_SHIFT: a page timer pays back, when due, the time other
 * documents' long tasks held the thread since it was armed. HTML allows
 * the extra wait; only the lower bound is guaranteed. 0 = wall clock.
 * NSQ_TIMER_OWN_SHIFT_MIN_MS: a timeout this long is a deadline and also
 * pays back the document's own long tasks (reCAPTCHA's 15 s waits against
 * its own 14.9 s task). 0 disables.
 */
#define NSQ_TIMER_FOREIGN_SHIFT 1
#define NSQ_TIMER_OWN_SHIFT_MIN_MS 10000
#define NSQ_TIMER_FOREIGN_CAP_MS 120000
/** ms of ALL documents' long tasks: a monotonic counter */
uint64_t nsq_all_longtask_ms(void);
/** ms of other documents' long tasks, as ctx's document sees them */
uint64_t nsq_foreign_longtask_ms(JSContext *ctx);

void js_window_forget_bw(struct browser_window *);
void nsk_image_src_attr_changed(dom_node *node);
extern char nsk_inline_doc_url[400];
extern int nsk_inline_line;
extern char nsk_jsbc_inline_origin[300];
void nsk_jsevent_dump(void);
void nsk_jsevent_reset(void);
void nsk_jsprof_dump(void);
void nsk_jsprof_reset(void);
void nsk_jstimer_dump(void);
void nsk_jstimer_reset(void);
void nsk_qsa_census(const char *sel, size_t sel_len, int first_only,
	unsigned int hits);
void nsk_qsa_census_dump(void (*emit)(const char *));

#endif
