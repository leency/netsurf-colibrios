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
 * Threads (realms) and running script in them: lifecycle, entering and
 * leaving, the promise job queue, the runaway-script watchdog.
 */

#include <assert.h>
#include <stdarg.h>
#include <string.h>
#include <nsutils/time.h>

#include "utils/log.h"
#include "utils/utils.h"
#include "netsurf/inttypes.h"

#include "javascript/quickjs/qjs_internal.h"
#include "javascript/content.h"
#include "javascript/quickjs/nsk_jsfix.h"
#include "javascript/quickjs/nsk_worker.h"
#include "javascript/quickjs/nsk_zlib.h"
#include "javascript/quickjs/nsk_audio.h"
#include "javascript/quickjs/js_wasm.h"
#include "kolibrios/kolibri_prof.h"
#include "kolibrios/kolibri_status.h"

#include "quickjs/generics.js.inc"
#include "quickjs/polyfill.js.inc"

/* polyfill/<name>.js: an array each and nsq_section_srcs[] (Makefile) */
struct nsq_section_src {
	const char *name;
	const unsigned char *src;
	const unsigned int *len;
};
#include "quickjs/polyfill_sections.inc"
#include "content/fetchers/https_kolibri.h"
#include "html/dom_event.h"
#include "kolibrios/gui.h"
#include "kolibrios/kolibri_debug.h"
#include "kolibrios/kolibri_split.h"

/* the engine's clock hooks (quickjs.c) */
extern void js__now_script_enter(void);
extern void js__now_script_leave(void);
extern void js__now_entry_reset(void);
extern void js__now_set_honest(int honest);


#define NSQ_EXEC_TIMEOUT_MS 120000	/* default runaway budget */
#define NSQ_LONGTASK_MIN_MS 50

/* ---- cleanups ---- */

void nsq_register_cleanup(JSContext *ctx, void (*fn)(void *pw), void *pw)
{
	jsheap *heap = nsq_heap(ctx);
	struct nsq_cleanup *c = malloc(sizeof(*c));

	if (c == NULL) {
		NSLOG(netsurf, ERROR, "cleanup registration lost: no memory");
		return;
	}
	c->thread = nsq_thread(ctx);
	c->fn = fn;
	c->pw = pw;
	c->next = heap->cleanups;
	heap->cleanups = c;
}

void nsq_unregister_cleanup(JSRuntime *rt, void (*fn)(void *pw), void *pw)
{
	jsheap *heap = JS_GetRuntimeOpaque(rt);
	struct nsq_cleanup **link;

	if (heap == NULL) {
		return;
	}
	link = &heap->cleanups;

	while (*link != NULL) {
		struct nsq_cleanup *c = *link;
		if (c->fn == fn && c->pw == pw) {
			*link = c->next;
			free(c);
			return;
		}
		link = &c->next;
	}
}

/** run the cleanups of one thread, or of all (thread NULL) */
static void nsq_run_cleanups(jsheap *heap, jsthread *thread)
{
	struct nsq_cleanup *todo = NULL;
	struct nsq_cleanup **link = &heap->cleanups;

	while (*link != NULL) {
		struct nsq_cleanup *c = *link;
		if (thread == NULL || c->thread == thread) {
			*link = c->next;
			c->next = todo;
			todo = c;
		} else {
			link = &c->next;
		}
	}
	while (todo != NULL) {
		struct nsq_cleanup *c = todo;
		todo = c->next;
		c->fn(c->pw);
		free(c);
	}
}

/* ---- the watchdog ---- */

void nsq_reset_start_time(jsheap *heap)
{
	js__now_entry_reset();
	(void)nsu_getmonotonic_ms(&heap->exec_start_time);
}

void nsq_restart_timeout(JSContext *ctx)
{
	nsq_reset_start_time(nsq_heap(ctx));
}

/** One excursion into the page from the interrupt handler: a delivery or a
 * paint can run script, and every entry restarts the watchdog budget. The
 * outer run's start is held across it and given back moved forward by what
 * the excursion took, so a once-a-second delivery cannot keep a runaway run
 * alive forever (worldometers.info, 242 s against 120 s). */
static void nsq_interrupt_act(jsheap *heap, void (*act)(uint64_t now_ns),
			      uint64_t now_ns)
{
	uint64_t start = heap->exec_start_time, t0, t1;

	(void)nsu_getmonotonic_ms(&t0);
	act(now_ns);
	(void)nsu_getmonotonic_ms(&t1);
	heap->exec_start_time = start != 0 ? start + (t1 - t0) : 0;
}

int nsq_interrupt_handler(JSContext *ctx, void *opaque)
{
	jsheap *heap = opaque;
	uint64_t now, budget;

	/* the steady cadence that makes this the sampling profiler too */
	nsk_jsprof_note(JS_GetRuntime(ctx));

	/* Nothing else reads the sockets while a script holds the loop; the
	 * drain rate-limits itself and never calls into the core. */
	nsk_net_drain_maybe();

	/* Once a second into a long run, hand what arrived to the page, then
	 * lay out and paint it (frontends/kolibrios/gui.c). The sampler's
	 * clock, so the idle case is two compares. */
	if (nsk_longnet_due(nsk_jsprof_last_ns)) {
		nsq_interrupt_act(heap, nsk_longnet_act, nsk_jsprof_last_ns);
	}
	if (nsk_longrun_due(nsk_jsprof_last_ns)) {
		nsq_interrupt_act(heap, nsk_longrun_act, nsk_jsprof_last_ns);
	}

#ifdef _KOLIBRIOS
	/* Stop or Escape in the window process while we were away in here */
	if (nsk_split_abort_pending()) {
		return 1;
	}
#endif

	if (nsk_test_deadline_passed()) {
		return 1;
	}
	if (heap->exec_start_time == 0) {
		return 0;
	}
	(void)nsu_getmonotonic_ms(&now);
	budget = heap->exec_timeout_ms != 0 ? heap->exec_timeout_ms
					    : NSQ_EXEC_TIMEOUT_MS;
	if (now > heap->exec_start_time + budget) {
		static uint64_t logged_start;
		if (logged_start != heap->exec_start_time) {
			char b[96];
			logged_start = heap->exec_start_time;
			snprintf(b, sizeof(b),
				 "JSWATCHDOG cut run_ms=%u budget_ms=%u\n",
				 (unsigned)(now - heap->exec_start_time),
				 (unsigned)budget);
			nsk_log(b);
		}
		return 1;
	}
	return 0;
}

/* ---- long tasks ---- */

static unsigned int nsq_entry_depth;
static uint64_t nsq_entry_t0;
static uint64_t nsq_longtask_total_ms;

uint64_t nsq_all_longtask_ms(void)
{
	return nsq_longtask_total_ms;
}

/** long tasks of every document but this one: what a page's own
 * PerformanceObserver must not be blamed for */
uint64_t nsq_foreign_longtask_ms(JSContext *ctx)
{
	jsthread *t = nsq_thread(ctx);
	return nsq_longtask_total_ms - (t != NULL ? t->longtask_own_ms : 0);
}

static void nsq_longtask_enter(void)
{
	if (nsq_entry_depth++ == 0) {
		(void)nsu_getmonotonic_ms(&nsq_entry_t0);
		js__now_script_enter();
	}
}

static void nsq_longtask_leave(jsthread *thread)
{
	uint64_t now, ms;

	if (nsq_entry_depth == 0 || --nsq_entry_depth != 0) {
		return;
	}
	js__now_script_leave();
	(void)nsu_getmonotonic_ms(&now);
	ms = now - nsq_entry_t0;
	if (ms >= NSQ_LONGTASK_MIN_MS) {
		nsq_longtask_total_ms += ms;
		thread->longtask_own_ms += ms;
	}
}

/* ---- rejections ---- */

/* A rejection with no handler yet is parked, and reported only once the job
 * queue has run dry: `Promise.reject(x).catch(f)` attaches its handler a
 * moment after rejecting. Fixed table: this is diagnostics. */
#define NSQ_PENDING_REJECTIONS 16

static struct {
	JSContext *ctx;
	JSValue promise;
	char *text;
	char *stack;
} nsq_rejections[NSQ_PENDING_REJECTIONS];

static void nsq_rejection_clear(unsigned int i)
{
	if (nsq_rejections[i].ctx == NULL) {
		return;
	}
	JS_FreeValue(nsq_rejections[i].ctx, nsq_rejections[i].promise);
	free(nsq_rejections[i].text);
	free(nsq_rejections[i].stack);
	nsq_rejections[i].ctx = NULL;
	nsq_rejections[i].text = NULL;
	nsq_rejections[i].stack = NULL;
}

static void nsq_report_pending_rejections(void)
{
	unsigned int i;

	for (i = 0; i < NSQ_PENDING_REJECTIONS; i++) {
		if (nsq_rejections[i].ctx == NULL) {
			continue;
		}
		NSLOG(jserrors, WARNING, "Unhandled promise rejection: %s",
		      nsq_rejections[i].text != NULL
		      ? nsq_rejections[i].text : "(unprintable reason)");
		if (nsq_rejections[i].stack != NULL) {
			NSLOG(jserrors, WARNING, "%s", nsq_rejections[i].stack);
		}
		nsq_rejection_clear(i);
	}
}

/** forget a closing realm's rejections */
static void nsq_forget_rejections(JSContext *ctx)
{
	unsigned int i;

	for (i = 0; i < NSQ_PENDING_REJECTIONS; i++) {
		if (nsq_rejections[i].ctx == ctx) {
			nsq_rejection_clear(i);
		}
	}
}

static void nsq_rejection_tracker(JSContext *ctx, JSValueConst promise,
				  JSValueConst reason, bool is_handled,
				  void *opaque)
{
	const char *msg;
	unsigned int i;

	(void)opaque;
	if (is_handled) {
		for (i = 0; i < NSQ_PENDING_REJECTIONS; i++) {
			if (nsq_rejections[i].ctx != NULL &&
			    JS_VALUE_GET_PTR(nsq_rejections[i].promise) ==
			    JS_VALUE_GET_PTR(promise)) {
				nsq_rejection_clear(i);
				break;
			}
		}
		return;
	}
	for (i = 0; i < NSQ_PENDING_REJECTIONS; i++) {
		if (nsq_rejections[i].ctx == NULL) {
			break;
		}
	}
	if (i == NSQ_PENDING_REJECTIONS) {
		return;
	}
	nsq_rejections[i].ctx = ctx;
	nsq_rejections[i].promise = JS_DupValue(ctx, promise);
	msg = JS_ToCString(ctx, reason);
	if (msg != NULL) {
		nsq_rejections[i].text = strdup(msg);
		JS_FreeCString(ctx, msg);
	}
	if (JS_IsObject(reason)) {
		JSValue stack = JS_GetPropertyStr(ctx, reason, "stack");
		if (JS_IsString(stack)) {
			msg = JS_ToCString(ctx, stack);
			if (msg != NULL) {
				nsq_rejections[i].stack = strdup(msg);
				JS_FreeCString(ctx, msg);
			}
		}
		JS_FreeValue(ctx, stack);
	}
}

/* ---- errors and calls ---- */

void nsq_report_exception(JSContext *ctx, const char *what)
{
	JSValue exc = JS_GetException(ctx);
	const char *msg = JS_ToCString(ctx, exc);

	NSLOG(jserrors, WARNING, "%s: %s", what,
	      msg != NULL ? msg : "(unprintable exception)");
	JS_FreeCString(ctx, msg);
	if (JS_IsObject(exc)) {
		JSValue stack = JS_GetPropertyStr(ctx, exc, "stack");
		if (JS_IsString(stack)) {
			msg = JS_ToCString(ctx, stack);
			if (msg != NULL) {
				NSLOG(jserrors, WARNING, "%s", msg);
				JS_FreeCString(ctx, msg);
			}
		}
		JS_FreeValue(ctx, stack);
	}
	JS_FreeValue(ctx, exc);
}

JSValue nsq_call(JSContext *ctx, JSValueConst fn, JSValueConst this_val,
		 int argc, JSValueConst *argv)
{
	JSValue r;

	nsq_reset_start_time(nsq_heap(ctx));
	r = JS_Call(ctx, fn, this_val, argc, argv);
	if (JS_IsException(r)) {
		nsq_report_exception(ctx, "Uncaught error in JS");
	}
	return r;
}

JSValue nsq_call_method(JSContext *ctx, JSValueConst obj, const char *name,
			int argc, JSValueConst *argv)
{
	JSValue fn = JS_GetPropertyStr(ctx, obj, name);
	JSValue r;

	if (JS_IsException(fn)) {
		nsq_report_exception(ctx, "Uncaught error in JS");
		return fn;
	}
	if (!JS_IsFunction(ctx, fn)) {
		JS_FreeValue(ctx, fn);
		return JS_UNDEFINED;
	}
	r = nsq_call(ctx, fn, obj, argc, argv);
	JS_FreeValue(ctx, fn);
	return r;
}

JSValue nsq_generic(JSContext *ctx, const char *name)
{
	jsthread *t = nsq_thread(ctx);

	if (t == NULL || !JS_IsObject(t->generics)) {
		return JS_UNDEFINED;
	}
	return JS_GetPropertyStr(ctx, t->generics, name);
}

/* ---- jobs ---- */

int nsk_parse_hold = 0;

void nsq_run_jobs(jsthread *thread)
{
	jsheap *heap = thread->heap;
	int ph;
	unsigned int njobs = 0;
	uint64_t t0;

	if (heap->draining_jobs) {
		return;
	}
	t0 = nsk_prof_now();
	heap->draining_jobs = true;
	ph = nsk_load_enter(NSK_LOAD_JS);
	for (;;) {
		JSContext *jobctx = NULL;
		int ret;

		nsq_reset_start_time(heap);
		ret = JS_ExecutePendingJob(heap->rt, &jobctx);
		if (ret == 0) {
			break;
		}
		njobs++;
		if (ret < 0) {
			nsq_report_exception(jobctx != NULL ? jobctx
							    : thread->ctx,
					     "Uncaught error in promise job");
		}
	}
	nsk_load_leave(ph);
	heap->draining_jobs = false;
	nsq_report_pending_rejections();
	{
		unsigned ms = (unsigned)((nsk_prof_now() - t0) / 1000000u);
		if (ms > 200) {
			char b[96];
			snprintf(b, sizeof(b), "JSJOBS n=%u ms=%u\n", njobs, ms);
			nsk_log(b);
		}
	}
}

/* ---- entering and leaving ---- */

static void nsq_destroythread(jsthread *thread);

/** clock honesty for the sites that measure it (see quickjs.c) */
static void nsq_clock_honesty(jsthread *thread)
{
	static const char *const honest_hosts[] = {
		"youtube.com", "youtu.be", "youtube-nocookie.com",
		"google.com", "googlevideo.com", "ytimg.com",
	};
	const char *h;
	int honest = 0;

	if (thread->mod_base == NULL ||
	    strncmp(thread->mod_base, "about:", 6) == 0) {
		return;
	}
	h = strstr(thread->mod_base, "://");
	if (h != NULL) {
		const char *e;
		size_t hl, i;

		h += 3;
		e = h + strcspn(h, "/:?#");
		hl = (size_t)(e - h);
		for (i = 0; i < sizeof(honest_hosts) / sizeof(honest_hosts[0]); i++) {
			size_t sl = strlen(honest_hosts[i]);
			if (hl >= sl && strncmp(e - sl, honest_hosts[i], sl) == 0 &&
			    (hl == sl || e[-(ptrdiff_t)sl - 1] == '.')) {
				honest = 1;
				break;
			}
		}
	}
	js__now_set_honest(honest);
}

void nsq_enter_thread(jsthread *thread)
{
	nsq_longtask_enter();
	if (thread->in_use == 0) {
		nsq_module_follow(thread);
		nsq_clock_honesty(thread);
		nsk_js_run_seq++;
	}
	thread->in_use++;
}

void nsq_leave_thread(jsthread *thread)
{
	assert(thread->in_use > 0);
	if (thread->in_use == 1 && !thread->pending_destroy &&
	    thread->no_jobs == 0 && nsk_parse_hold == 0) {
		nsq_run_jobs(thread);
	}
	thread->in_use--;
	nsq_longtask_leave(thread);
	if (thread->in_use == 0 && thread->pending_destroy) {
		nsq_destroythread(thread);
	}
}

void nsq_enter(JSContext *ctx)
{
	jsthread *t = nsq_thread(ctx);
	if (t != NULL) {
		nsq_enter_thread(t);
	}
}

void nsq_leave(JSContext *ctx)
{
	jsthread *t = nsq_thread(ctx);
	if (t != NULL) {
		nsq_leave_thread(t);
	}
}

/* exported interface documented in js.h */
void js_parse_hold(int delta)
{
	nsk_parse_hold += delta;
	if (nsk_parse_hold < 0) {
		nsk_parse_hold = 0;
	}
}

/* exported interface documented in js.h */
void js_drain_jobs(jsthread *thread)
{
	if (thread == NULL || thread->pending_destroy) {
		return;
	}
	nsq_enter_thread(thread);
	nsq_leave_thread(thread);
}

/* ---- running scripts ---- */

/** compile and run a script, as a classic script; the completion value
 * as a C boolean */
static bool nsq_eval(jsthread *thread, const char *src, size_t len,
		     const char *name, bool *ok)
{
	JSContext *ctx = thread->ctx;
	JSValue r;
	bool ret;

	nsq_reset_start_time(thread->heap);
	/* through the bytecode caches: disc for big network scripts,
	 * memory for the built-in bundles (qjs_prof.c) */
	r = nsq_compile_script(ctx, src, len,
			       name != NULL ? name : "?unknown source?");
	if (!JS_IsException(r)) {
		r = JS_EvalFunction(ctx, r);
	}
	if (JS_IsException(r)) {
		nsq_report_exception(ctx, "Uncaught error in JS");
		*ok = false;
		return false;
	}
	*ok = true;
	ret = JS_ToBool(ctx, r) > 0;
	JS_FreeValue(ctx, r);
	return ret;
}

static const char *jsexec_tail(const char *name)
{
	size_t n;

	if (name == NULL) {
		return "?";
	}
	n = strlen(name);
	return (n > 90) ? name + (n - 90) : name;
}

/* exported interface documented in js.h */
bool js_exec(jsthread *thread, const uint8_t *txt, size_t txtlen,
	     const char *name)
{
	uint64_t t0 = nsk_prof_begin(), t_run;
	char *fixed = NULL;
	bool ok = false, ret = false;
	int ph;
	char b[192];

	assert(thread != NULL);
	if (txt == NULL || txtlen == 0 || thread->pending_destroy) {
		return false;
	}
	nsk_activity("Running scripts");
	ph = nsk_load_enter(NSK_LOAD_JS);

	{
		size_t fixedlen = 0;
		fixed = nsk_jsfix_source(txt, txtlen, &fixedlen, name);
		if (fixed != NULL) {
			txt = (const uint8_t *)fixed;
			txtlen = fixedlen;
		}
	}

	nsq_enter_thread(thread);
	snprintf(b, sizeof(b), "JSEXEC begin mode=script bytes=%" PRIsizet
		 " name=%s\n", txtlen, jsexec_tail(name));
	nsk_log(b);
	t_run = nsk_prof_now();
	ret = nsq_eval(thread, (const char *)txt, txtlen, name, &ok);
	snprintf(b, sizeof(b), "JSEXEC %s run_ms=%u name=%s\n",
		 ok ? "end mode=script" : "run-fail",
		 (unsigned)((nsk_prof_now() - t_run) / 1000000u),
		 jsexec_tail(name));
	nsk_log(b);

	/* while parsing holds jobs back, a script's own microtasks still
	 * run at its end, as a browser's would */
	if (nsk_parse_hold > 0 && !thread->pending_destroy &&
	    thread->no_jobs == 0) {
		nsq_run_jobs(thread);
	}
	nsq_leave_thread(thread);
	free(fixed);

	nsk_load_leave(ph);
	nsk_prof_end(NSK_PROF_JS, t0);
	nsk_activity("Running scripts");
	return ret;
}

/* ---- threads ---- */

static bool nsq_run_startup(jsthread *thread, const char *name,
			    const char *src, size_t len)
{
	bool ok;

	(void)nsq_eval(thread, src, len, name, &ok);
	if (!ok) {
		NSLOG(netsurf, CRITICAL, "%s failed", name);
	}
	return ok;
}

#define NSQ_SECTIONS_KEY "\x01\x01NSK_sections"

/* Compile polyfill/<name>.js, each file to the function it is, and park
 * them under a hidden key for polyfill.js to run by name (section()). A
 * file that does not compile is left out; polyfill.js reports it missing. */
static void nsq_install_sections(jsthread *thread)
{
	JSContext *ctx = thread->ctx;
	JSValue table = JS_NewObject(ctx);
	JSValue global;
	char fname[64];
	size_t i;

	if (JS_IsException(table)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		return;
	}
	nsq_reset_start_time(thread->heap);
	for (i = 0; i < sizeof(nsq_section_srcs) / sizeof(nsq_section_srcs[0]);
	     i++) {
		const struct nsq_section_src *s = &nsq_section_srcs[i];
		JSValue fn;

		snprintf(fname, sizeof(fname), "polyfill/%s.js", s->name);
		fn = nsq_compile_script(ctx, (const char *)s->src, *s->len,
					fname);
		if (!JS_IsException(fn)) {
			fn = JS_EvalFunction(ctx, fn);
		}
		if (JS_IsException(fn)) {
			nsq_report_exception(ctx, fname);
			continue;
		}
		JS_DefinePropertyValueStr(ctx, table, s->name, fn,
					  JS_PROP_C_W_E);
	}
	global = JS_GetGlobalObject(ctx);
	JS_DefinePropertyValueStr(ctx, global, NSQ_SECTIONS_KEY, table,
				  JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
	JS_FreeValue(ctx, global);
}

/* The key is readable by name from page code: gone before any runs. */
static void nsq_drop_sections(jsthread *thread)
{
	JSContext *ctx = thread->ctx;
	JSValue global = JS_GetGlobalObject(ctx);
	JSAtom a = JS_NewAtom(ctx, NSQ_SECTIONS_KEY);

	JS_DeleteProperty(ctx, global, a, 0);
	JS_FreeAtom(ctx, a);
	JS_FreeValue(ctx, global);
}

/* Copy the binding's "__ns" + capital members off Window.prototype onto
 * the global before the Firefox shape (polyfill.js) swaps the prototype
 * for an empty one: plumbing the polyfill reads through the global. */
static void nsq_keep_plumbing(JSContext *ctx)
{
	JSValue global = JS_GetGlobalObject(ctx);
	JSValue proto = JS_GetPrototype(ctx, global);
	JSPropertyEnum *tab = NULL;
	uint32_t n = 0, i;

	if (JS_IsObject(proto) &&
	    JS_GetOwnPropertyNames(ctx, &tab, &n, proto,
				   JS_GPN_STRING_MASK) == 0) {
		for (i = 0; i < n; i++) {
			JSPropertyDescriptor d;
			const char *s = JS_AtomToCString(ctx, tab[i].atom);
			bool want = s != NULL &&
				((strncmp(s, "__ns", 4) == 0 &&
				  s[4] >= 'A' && s[4] <= 'Z') ||
				 strcmp(s, "nsMse") == 0 ||
				 strcmp(s, "nsBufferToDataURL") == 0);

			JS_FreeCString(ctx, s);
			if (!want ||
			    JS_GetOwnProperty(ctx, NULL, global, tab[i].atom) != 0 ||
			    JS_GetOwnProperty(ctx, &d, proto, tab[i].atom) <= 0) {
				continue;
			}
			JS_DefineProperty(ctx, global, tab[i].atom, d.value,
					  d.getter, d.setter,
					  d.flags | JS_PROP_HAS_CONFIGURABLE |
					  JS_PROP_HAS_ENUMERABLE |
					  (JS_IsUndefined(d.getter) &&
					   JS_IsUndefined(d.setter)
					   ? JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE
					   : JS_PROP_HAS_GET | JS_PROP_HAS_SET));
			JS_FreeValue(ctx, d.value);
			JS_FreeValue(ctx, d.getter);
			JS_FreeValue(ctx, d.setter);
		}
		JS_FreePropertyEnum(ctx, tab, n);
	}
	JS_FreeValue(ctx, proto);
	JS_FreeValue(ctx, global);
}

static JSValue nsq_methodize(JSContext *ctx, JSValueConst this_val,
			     int argc, JSValueConst *argv)
{
	(void)this_val;
	if (argc < 1) {
		return JS_FALSE;
	}
	return JS_NewBool(ctx, JS_NSK_MakeMethodLike(ctx, argv[0]));
}

/** the Firefox shape polyfill.js keeps under a plumbing key */
static void nsq_run_shape(jsthread *thread)
{
	static const char shape_js[] =
		"(function(){var f=this['\\x01\\x01NSK_ffShape'];"
		"if(typeof f==='function')f.call(this);}).call(this);";
	JSContext *ctx = thread->ctx;
	JSValue global = JS_GetGlobalObject(ctx);
	bool ok;

	nsq_keep_plumbing(ctx);
	JS_DefinePropertyValueStr(ctx, global, "\x01\x01NSK_methodize",
				  JS_NewCFunction(ctx, nsq_methodize,
						  "methodize", 1),
				  JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
	(void)nsq_eval(thread, shape_js, sizeof(shape_js) - 1,
		       "polyfill.js", &ok);
	JS_DeleteProperty(ctx, global,
			  JS_NewAtom(ctx, "\x01\x01NSK_methodize"), 0);
	JS_FreeValue(ctx, global);
}

/** take generics.js's NetSurf table off the global, and the realm's
 * DOMException for nsq_throw_dom */
static void nsq_take_generics(jsthread *thread)
{
	JSContext *ctx = thread->ctx;
	JSValue global = JS_GetGlobalObject(ctx);
	JSAtom a = JS_NewAtom(ctx, "NetSurf");

	thread->generics = JS_GetProperty(ctx, global, a);
	JS_DeleteProperty(ctx, global, a, 0);
	JS_FreeAtom(ctx, a);
	thread->dom_exception = JS_GetPropertyStr(ctx, global, "DOMException");
	{
		/* DOMRect is the polyfill's; rects are made in C */
		JSValue rect = JS_GetPropertyStr(ctx, global, "DOMRect");
		thread->domrect_proto = JS_IsObject(rect) ?
			JS_GetPropertyStr(ctx, rect, "prototype") : JS_UNDEFINED;
		JS_FreeValue(ctx, rect);
	}
	JS_FreeValue(ctx, global);
}

static void nsq_run_prescript(jsthread *thread)
{
	size_t plen = 0;
	const char *psrc = nsk_prescript_get(&plen);
	bool ok;

	if (psrc != NULL && plen > 0) {
		(void)nsq_eval(thread, psrc, plen, "prescript.js", &ok);
	}
}

/* exported interface documented in js.h */
nserror js_newthread(jsheap *heap, void *win_priv, void *doc_priv,
		     bool borrowed_heap, jsthread **thread)
{
	jsthread *t;
	JSValue global;
	JSRuntime *rt;

	assert(heap != NULL && !heap->pending_destroy);
	(void)borrowed_heap;	/* every realm has its own prototypes */
	*thread = NULL;

	t = calloc(1, sizeof(*t));
	if (t == NULL) {
		return NSERROR_NOMEM;
	}
	t->heap = heap;
	t->bw = win_priv;
	t->htmlc = doc_priv;
	t->thread_idx = heap->next_thread++;
	t->ctx = JS_NewContext(heap->rt);
	if (t->ctx == NULL) {
		free(t);
		return NSERROR_NOMEM;
	}
	JS_SetContextOpaque(t->ctx, t);
	rt = heap->rt;
	JS_SetHostPromiseRejectionTracker(rt, nsq_rejection_tracker, NULL);

	t->next = heap->threads;
	heap->threads = t;
	heap->live_threads++;

	nsk_wasm_install(t->ctx);

	if (!nsq_realm_setup(t)) {
		NSLOG(netsurf, CRITICAL, "realm setup failed");
		goto fail;
	}

	/* the Window: the global object, with Window.prototype under it
	 * (nsq_realm_setup) and the private data here */
	t->win = calloc(1, sizeof(*t->win));
	if (t->win == NULL) {
		goto fail;
	}
	global = JS_GetGlobalObject(t->ctx);
	nsq_window___init(t->ctx, global, t->win, win_priv, doc_priv);
	nsq_global_register(global, t->win);
	JS_FreeValue(t->ctx, global);

	/* picked up (and removed) by polyfill.js, so before it */
	nsk_zlib_install(t->ctx);
	nsk_audio_install(t->ctx);

	JS_NskSetRevealHidden(rt, true);
	nsq_install_sections(t);
	if (!nsq_run_startup(t, "polyfill.js", (const char *)polyfill_js,
			     polyfill_js_len)) {
		nsq_drop_sections(t);
		JS_NskSetRevealHidden(rt, false);
		goto fail;
	}
	nsq_drop_sections(t);
	if (!nsq_run_startup(t, "generics.js", (const char *)generics_js,
			     generics_js_len)) {
		JS_NskSetRevealHidden(rt, false);
		goto fail;
	}
	JS_NskSetRevealHidden(rt, false);
	nsq_take_generics(t);

	nsq_ce_install(t);
	nsq_named_install(t);
	nsq_run_shape(t);
	nsq_run_prescript(t);

	*thread = t;
	return NSERROR_OK;

fail:
	t->pending_destroy = true;
	nsq_destroythread(t);
	return NSERROR_INIT_FAILED;
}

/* No more timers, and no browser window: see Window.bnd */
static void nsq_call_closedown(jsthread *thread)
{
	if (thread->win != NULL) {
		nsq_window_closedown(thread->win);
	}
}

/* exported interface documented in js.h */
nserror js_closethread(jsthread *thread)
{
	if (thread->closed) {
		return NSERROR_OK;
	}
	thread->closed = true;
	nsq_call_closedown(thread);
	nsk_worker_orphan(thread);
	nsq_run_cleanups(thread->heap, thread);
	/* the window and document may go before the thread does */
	thread->bw = NULL;
	thread->htmlc = NULL;
	nsq_module_drop_thread(thread->heap, thread);
	nsq_forget_rejections(thread->ctx);
	return NSERROR_OK;
}

static void nsq_destroyheap(jsheap *heap);

static void nsq_destroythread(jsthread *thread)
{
	jsheap *heap = thread->heap;
	jsthread **link;

	assert(thread->in_use == 0 && thread->pending_destroy);

	if (!thread->closed) {
		nsq_call_closedown(thread);
		nsq_run_cleanups(heap, thread);
	}
	nsq_module_drop_thread(heap, thread);
	nsq_forget_rejections(thread->ctx);

	if (thread->win != NULL) {
		nsq_global_forget(thread->win);
		nsq_window___fini(heap->rt, thread->win);
		free(thread->win);
		thread->win = NULL;
	}
	nsq_realm_teardown(thread);

	for (link = &heap->threads; *link != NULL; link = &(*link)->next) {
		if (*link == thread) {
			*link = thread->next;
			break;
		}
	}
	/* what other realms still hold of this one keeps it alive; the
	 * context goes when the last of that does */
	JS_SetContextOpaque(thread->ctx, NULL);
	JS_FreeContext(thread->ctx);
	free(thread->mod_base);
	free(thread);

	heap->live_threads--;
	if (heap->pending_destroy && heap->live_threads == 0) {
		nsq_destroyheap(heap);
	} else {
		/* a closed page's cycles go now, not at the next threshold:
		 * the heap of a long-lived tab otherwise carries every page
		 * it has shown */
		JS_RunGC(heap->rt);
	}
}

/* exported interface documented in js.h */
void js_destroythread(jsthread *thread)
{
	thread->pending_destroy = true;
	if (thread->in_use == 0) {
		nsq_destroythread(thread);
	}
}

static void nsq_destroyheap(jsheap *heap)
{
	assert(heap->pending_destroy && heap->live_threads == 0);
	nsq_run_cleanups(heap, NULL);
	nsk_jsprof_forget(heap->rt);
	JS_FreeRuntime(heap->rt);
	free(heap->module_base);
	free(heap);
}

/* exported interface documented in js.h */
void js_destroyheap(jsheap *heap)
{
	heap->pending_destroy = true;
	if (heap->live_threads == 0) {
		nsq_destroyheap(heap);
	}
}

/* exported interface documented in js.h */
void js_initialise(void)
{
	nsq_prof_install();
	javascript_init();
}

/* exported interface documented in js.h */
void js_finalise(void)
{
}
