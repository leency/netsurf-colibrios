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
 * Heap and thread internals shared by the core's own files only.
 */

#ifndef NETSURF_JAVASCRIPT_QUICKJS_QJS_INTERNAL_H
#define NETSURF_JAVASCRIPT_QUICKJS_QJS_INTERNAL_H

#include "javascript/quickjs/qjs.h"
#include "quickjs/private.h"
#include "quickjs/prototype.h"

/** A cleanup armed by a binding; see nsq_register_cleanup(). */
struct nsq_cleanup {
	struct nsq_cleanup *next;
	jsthread *thread;	/**< owner, NULL once the thread is gone */
	void (*fn)(void *pw);
	void *pw;
};

/** One slot of a pointer -> wrapper map. */
struct nsq_ptr_slot {
	void *key;		/**< NULL: empty, NSQ_PTR_TOMB: deleted */
	JSValue obj;		/**< owned */
};
#define NSQ_PTR_TOMB ((void *)1)

/** A realm's map from libdom objects to their one wrapper: open
 * addressing, power-of-two size, strong references. */
struct nsq_ptrmap {
	struct nsq_ptr_slot *slots;
	unsigned int size;
	unsigned int used;	/**< live + tombstones */
};

JSValue nsq_ptrmap_get(JSContext *ctx, struct nsq_ptrmap *m, void *key);
bool nsq_ptrmap_put(JSContext *ctx, struct nsq_ptrmap *m, void *key,
		    JSValueConst obj);
void nsq_ptrmap_del(JSContext *ctx, struct nsq_ptrmap *m, void *key);
void nsq_ptrmap_free(JSContext *ctx, struct nsq_ptrmap *m);

/** A dynamic import parked while its module is fetched. */
struct nsq_module_import {
	struct nsq_module_import *next;
	char *basename;
	char *specifier;
	JSValue resolve;
	JSValue reject;
	unsigned waits;
	jsthread *thread;
};

struct jsheap {
	JSRuntime *rt;
	jsthread *threads;		/**< live threads, newest first */
	struct nsq_cleanup *cleanups;
	unsigned int next_thread;
	unsigned int live_threads;
	bool pending_destroy;

	/** Start of the current uninterrupted run, and its budget (ms). */
	uint64_t exec_start_time;
	uint64_t exec_timeout_ms;
	unsigned int timeout_holds;

	/* modules: the runtime has one loader, bound to whichever thread
	 * last ran script (see nsq_enter) */
	js_module_source_fn module_source;
	js_module_request_fn module_request;
	js_module_cancel_fn module_cancel;
	js_module_map_fn module_map;
	char *module_base;
	void *module_pw;
	struct nsq_module_import *module_imports;
	struct nsq_module_import **module_resuming;
	jsthread *module_thread;
	bool draining_jobs;
};

/** An event on its way to a target off the node tree (qjs_events.c). */
struct nsq_evpass {
	struct nsq_evpass *prev;
	struct dom_event *evt;
	JSValue target;		/**< borrowed; undefined: the node target */
	JSValue current;	/**< borrowed */
};

struct jsthread {
	jsthread *next;			/**< in heap->threads */
	jsheap *heap;
	JSContext *ctx;
	unsigned int thread_idx;
	unsigned int in_use;		/**< nested enters */
	unsigned int no_jobs;		/**< leave without draining jobs */
	bool pending_destroy;
	bool closed;			/**< js_closethread ran */

	struct browser_window *bw;	/**< window this realm runs in */
	struct html_content *htmlc;	/**< document this realm runs */
	window_private_t *win;		/**< the global's private data */

	struct nsq_ptrmap nodes;	/**< dom_node -> wrapper */
	struct nsq_ptrmap events;	/**< dom_event -> wrapper */
	struct nsq_evpass *evpass;	/**< innermost off-tree dispatch */

	/** interface objects, by class */
	JSValue ctors[NSQ_ALL_CLASSES];
	JSValue generics;		/**< generics.js NetSurf table */
	JSValue dom_exception;		/**< the realm's DOMException */
	JSValue regexp;			/**< the realm's own RegExp */
	JSValue regexp_test;		/**< and RegExp.prototype.test */
	JSValue is_trusted_get;		/**< shared own isTrusted getter */
	JSValue domrect_proto;		/**< DOMRect.prototype (polyfill) */
	JSValue proxies;		/**< WindowProxy stand-ins, by id */
	char *clip_sel;			/**< last select()ed field text */
	size_t clip_sel_len;

	uint64_t longtask_own_ms;
	JSContext *prev_active;

	js_module_source_fn mod_source;
	js_module_request_fn mod_request;
	js_module_cancel_fn mod_cancel;
	void *mod_pw;
	char *mod_base;
};

/** The class a node is wrapped as. */
int nsq_node_class(struct dom_node *node);
/** Parent of a class, NSQ_CLASS_NONE for a root. */
int nsq_class_parent(int klass);
/** JSClassID of any class, generated or core. */
JSClassID nsq_any_class_id(int klass);

/** Exotic behaviour of class k (indexed/named lists), or NULL
 * (qjs_lists.c). */
const JSClassExoticMethods *nsq_class_exotic(int k);
void nsq_lists_realm_setup(JSContext *ctx);

/** ES modules (qjs_modules.c): the loader follows the running thread, and
 * a closing thread's pending loads are dropped. */
void nsq_module_follow(jsthread *thread);
void nsq_module_drop_thread(jsheap *heap, jsthread *thread);

/** Custom elements (qjs_ce.c): hand the realm's prototypes to the
 * registry in generics.js. */
void nsq_ce_install(jsthread *thread);

/* ---- profiler and bytecode cache (qjs_prof.c) ---- */
extern int nsq_prof_enabled;
extern uint64_t nsk_jsprof_last_ns;
uint64_t nsq_now_ns(void);
void nsq_prof_install(void);
void nsk_jsprof_note(JSRuntime *rt);
void nsk_jsprof_forget(JSRuntime *rt);
/** Compile a classic script through the bytecode cache. */
JSValue nsq_compile_script(JSContext *ctx, const char *src, size_t len,
			   const char *filename);
JSValue nsq_jsbc_module_load(JSContext *jctx, const char *url,
			     const char *src, size_t len);
void nsq_jsbc_module_store(JSContext *jctx, const char *url,
			   const char *src, size_t len, JSValueConst mod);
void nsq_jsbc_flush(void);
void nsq_bcmem_drop(void);

/** Realm globals: unwrapping `window` (qjs_core.c). */
void nsq_global_register(JSValueConst g, window_private_t *win);
void nsq_global_forget(window_private_t *win);

/** Named properties objects (qjs_named.c): their exotic hooks, their
 * finalizer, and splicing them into a realm's Window and Document chains. */
const JSClassExoticMethods *nsq_named_exotic(int klass);
void nsq_named_finalizer(JSRuntime *rt, JSValueConst val);
void nsq_named_install(jsthread *thread);

/** Enter/leave script for thread (qjs_exec.c); leave drains jobs. */
void nsq_enter_thread(jsthread *thread);
void nsq_leave_thread(jsthread *thread);

/** Take every libdom listener of this realm off its node. */
void nsq_events_realm_teardown(jsthread *t);
enum {
	NSQ_PASS_ALL,		/**< not on a tree: every listener */
	NSQ_PASS_CAPTURE,	/**< capture listeners only */
	NSQ_PASS_BUBBLE,	/**< the rest, and the handler */
};
/** Run target's listeners for ev, one pass. */
void nsq_fire_listeners(JSContext *ctx, JSValueConst target,
			JSValueConst ev, int pass);

/** Build a realm's prototypes, interface objects and global (qjs_core.c). */
bool nsq_realm_setup(jsthread *thread);
void nsq_realm_teardown(jsthread *thread);

/** Timeout handling (qjs_exec.c). */
int nsq_interrupt_handler(JSContext *ctx, void *opaque);
void nsq_reset_start_time(jsheap *heap);
void nsq_run_jobs(jsthread *thread);

/* Window.bnd: the browsing context is being discarded */
void nsq_window_closedown(window_private_t *priv);

bool nsk_click_default_action(struct dom_node *node);

#endif
