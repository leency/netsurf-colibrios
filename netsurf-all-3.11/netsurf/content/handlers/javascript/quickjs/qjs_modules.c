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
 * ES modules: the runtime's module loader, import maps, import.meta, JSON
 * modules, dynamic import() of modules not yet fetched, and running a
 * `<script type="module">`.
 *
 * The engine links a module graph synchronously, so the loader can only hand
 * it sources already in memory; the document fetches the static graph before
 * evaluation begins (html_module_graph_fetch). A dynamic import whose module
 * is not there is parked through the engine's fetch hook and resumed with
 * JS_LoadModuleResume() once the document has fetched it.
 *
 * The loader is one per RUNTIME, but what it reads belongs to a document, so
 * it is bound to whichever document is about to run script (heap fields
 * module_*, see qjs_internal.h); each thread keeps its own copy of its hooks
 * (thread->mod_*) so the binding can follow it.
 */

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <nsutils/base64.h>
#include <nsutils/time.h>

#include "utils/log.h"
#include "utils/nsurl.h"
#include "utils/url.h"
#include "utils/utils.h"
#include "netsurf/inttypes.h"

#include "javascript/quickjs/qjs_internal.h"
#include "javascript/quickjs/nsk_jsfix.h"
#include "kolibrios/kolibri_prof.h"
#include "kolibrios/kolibri_status.h"

/* content/fetchers/https_kolibri.h: service the sockets at a seam where no
 * bytecode runs (and so no interrupt handler would) */
extern void nsk_net_drain_maybe(void);

/* Phase timings filled in by JS_EvalFunction()/js_link_module() (quickjs.c) */
extern uint64_t nsk_qjs_evalfn_create_ns;
extern uint64_t nsk_qjs_evalfn_link_ns;
extern uint64_t nsk_qjs_evalfn_eval_ns;
extern uint64_t nsk_qjs_link_resolve_ns;
extern uint64_t nsk_qjs_link_init_ns;
extern unsigned int nsk_qjs_link_modules;


static void mod_ready(void *pw);
static int mod_fetch(JSContext *ctx, void *opaque, const char *basename,
		     const char *specifier, JSValueConst resolve,
		     JSValueConst reject);

/* ---- small helpers ---- */

static void mod_log(const char *fmt, ...)
{
	char b[400];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(b, sizeof(b) - 1, fmt, ap);
	va_end(ap);
	if (n < 0) {
		return;
	}
	if ((size_t) n > sizeof(b) - 2) {
		n = sizeof(b) - 2;
	}
	b[n] = '\n';
	b[n + 1] = '\0';
	nsk_log(b);
}

/** The last stretch of a long name: what tells two chunk URLs apart. */
static const char *mod_tail(const char *name)
{
	size_t n;

	if (name == NULL) {
		return "?";
	}
	n = strlen(name);
	return (n > 90) ? name + (n - 90) : name;
}

static unsigned mod_ms(uint64_t t0)
{
	return (unsigned) ((nsk_prof_now() - t0) / 1000000u);
}

/**
 * Copy a source into a NUL-terminated buffer: JS_Eval reads one past the end
 * as its EOF sentinel, and sources arrive as a pointer into a fetch buffer.
 */
static char *mod_dupz(const uint8_t *src, size_t len)
{
	char *buf = malloc(len + 1);

	if (buf != NULL) {
		memcpy(buf, src, len);
		buf[len] = '\0';
	}
	return buf;
}

/**
 * Does this begin with a URL scheme (RFC 3986: ALPHA *(ALPHA / DIGIT / "+" /
 * "-" / ".") ":")? Tells a real base URL from the engine's synthetic script
 * names ("?inline script?", "<input>").
 */
static bool mod_url_is_absolute(const char *s)
{
	const char *p = s;

	if (s == NULL || !isalpha((unsigned char) *p)) {
		return false;
	}
	for (p++; *p != '\0'; p++) {
		if (*p == ':') {
			return true;
		}
		if (!isalnum((unsigned char) *p) &&
		    *p != '+' && *p != '-' && *p != '.') {
			return false;
		}
	}
	return false;
}

/* ---- resolution ---- */

/**
 * Resolve an import specifier against the importing module's URL.
 *
 * The engine keys modules by the string this returns, so it must be the
 * absolute URL, spelled the same way every time, or a module imported by two
 * others is instantiated twice. nsurl gives both.
 */
static char *mod_normalize(JSContext *ctx, const char *base_name,
			   const char *name, void *opaque)
{
	jsheap *heap = opaque;
	nsurl *base = NULL, *joined = NULL;
	char *mapped = NULL;
	char *ret;

	/* The document's import map first: it alone gives a BARE specifier
	 * ("react", "@rhds/elements/...") a meaning, and joining one onto
	 * the importer's URL makes a sibling certain to 404 (redhat.com's
	 * lazy footer). No entry answers NULL: resolve as written. */
	if (heap != NULL && heap->module_map != NULL) {
		mapped = heap->module_map(heap->module_pw, name);
		if (mapped != NULL) {
			name = mapped;
		}
	}

	/* The importer's name is not always a URL. import() is legal outside
	 * the module goal -- an inline classic script ("?inline script?"),
	 * eval or new Function ("<input>", or Firefox-style
	 * "https://host/app.js line 12 > eval", which has a scheme and is
	 * still not the importer's URL). The document's base is what a
	 * relative specifier there resolves against, as a relative href in
	 * the same markup would. Tested for a scheme rather than parsed:
	 * nsurl_create() assumes http:// for a string without one. */
	if (!mod_url_is_absolute(base_name) ||
	    strstr(base_name, " > eval") != NULL ||
	    strstr(base_name, " > Function") != NULL) {
		base_name = (heap != NULL) ? heap->module_base : NULL;
	}

	if (base_name == NULL || nsurl_create(base_name, &base) != NSERROR_OK) {
		/* the specifier is all there is; if it is not absolute the
		 * loader simply will not find it */
		ret = js_strdup(ctx, name);
	} else {
		if (nsurl_join(base, name, &joined) == NSERROR_OK) {
			ret = js_strdup(ctx, nsurl_access(joined));
			nsurl_unref(joined);
		} else {
			ret = js_strdup(ctx, name);
		}
		nsurl_unref(base);
	}
	free(mapped);
	return ret;
}

/* ---- import.meta ---- */

/**
 * import.meta.resolve(specifier): the URL an import of it from this module
 * would load, through the same normalizer and import map. Vite's preload
 * helper resolves every CSS chunk of a lazy route with it (chatgpt.com's
 * citation pills had no stylesheet without it).
 */
static JSValue mod_meta_resolve(JSContext *ctx, JSValueConst this_val,
				int argc, JSValueConst *argv, int magic,
				JSValue *data)
{
	const char *base, *spec;
	char *resolved;
	JSValue ret;

	(void) this_val;
	(void) magic;
	spec = JS_ToCString(ctx, argc > 0 ? argv[0] : JS_UNDEFINED);
	if (spec == NULL) {
		return JS_EXCEPTION;
	}
	base = JS_ToCString(ctx, data[0]);
	resolved = mod_normalize(ctx, base, spec, nsq_heap(ctx));
	JS_FreeCString(ctx, spec);
	if (base != NULL) {
		JS_FreeCString(ctx, base);
	}
	if (resolved == NULL) {
		return JS_ThrowOutOfMemory(ctx);
	}
	ret = JS_NewString(ctx, resolved);
	js_free(ctx, resolved);
	return ret;
}

/** import.meta of a module: `url` and `resolve` against it. Every webpack
 * bundle takes its publicPath from import.meta.url ("Automatic publicPath
 * is not supported in this browser" otherwise -- github.com's React). */
static void mod_set_meta(JSContext *ctx, JSModuleDef *m, const char *url)
{
	JSValue meta = JS_GetImportMeta(ctx, m);
	JSValue murl;

	if (JS_IsException(meta)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		return;
	}
	murl = JS_NewString(ctx, url);
	JS_DefinePropertyValueStr(ctx, meta, "url", JS_DupValue(ctx, murl),
				  JS_PROP_C_W_E);
	/* the function takes its own reference to murl */
	JS_DefinePropertyValueStr(ctx, meta, "resolve",
		JS_NewCFunctionData(ctx, mod_meta_resolve, 1, 0, 1, &murl),
		JS_PROP_C_W_E);
	JS_FreeValue(ctx, murl);
	JS_FreeValue(ctx, meta);
}

/* ---- sources ---- */

/**
 * Decode a data: module URL into its text: the one kind of module that can
 * be produced inside the loader with no prefetch. bing.com probes native
 * dynamic import with import('data:text/javascript;base64,...') and routes
 * every lazy chunk through the importer that gives back.
 *
 * \return malloc()ed NUL-terminated source, or NULL (not data:, or broken)
 */
static char *mod_data_url(const char *name, size_t *out_len)
{
	const char *comma;
	bool b64;
	char *unescaped = NULL, *ret;
	size_t unescaped_len = 0;
	uint8_t *decoded = NULL;
	size_t decoded_len = 0;

	if (strncmp(name, "data:", 5) != 0) {
		return NULL;
	}
	comma = strchr(name + 5, ',');
	if (comma == NULL) {
		return NULL;
	}
	b64 = (comma - name >= 7) && strncmp(comma - 7, ";base64", 7) == 0;

	if (url_unescape(comma + 1, 0, &unescaped_len, &unescaped) !=
			NSERROR_OK) {
		return NULL;
	}
	if (!b64) {
		*out_len = unescaped_len;
		return unescaped;
	}
	if (nsu_base64_decode_alloc((const uint8_t *) unescaped,
				    unescaped_len, &decoded,
				    &decoded_len) != NSUERROR_OK ||
	    decoded == NULL) {
		free(unescaped);
		return NULL;
	}
	free(unescaped);
	ret = mod_dupz(decoded, decoded_len);
	free(decoded);
	*out_len = decoded_len;
	return ret;
}

/**
 * A module's source: decoded from a data: URL, or what the document fetched.
 * \a owned is set to a buffer the caller frees, when there is one.
 */
static const uint8_t *mod_source(jsheap *heap, const char *url, size_t *len,
				 char **owned)
{
	const uint8_t *src;

	*owned = mod_data_url(url, len);
	if (*owned != NULL) {
		return (const uint8_t *) *owned;
	}
	if (heap == NULL || heap->module_source == NULL) {
		return NULL;
	}
	src = heap->module_source(heap->module_pw, url, len);
	return (src != NULL && *len > 0) ? src : NULL;
}

/* ---- import attributes ---- */

/** The `type` an import asks for: NULL for none (JavaScript). */
static const char *mod_attr_type(JSContext *ctx, JSValueConst attributes)
{
	JSValue t;
	const char *s;

	if (!JS_IsObject(attributes)) {
		return NULL;
	}
	t = JS_GetPropertyStr(ctx, attributes, "type");
	s = JS_IsString(t) ? JS_ToCString(ctx, t) : NULL;
	JS_FreeValue(ctx, t);
	return s;
}

/**
 * Which `with { ... }` an import may carry (HTML: the supported keys are
 * ["type"], and the module types JavaScript and "json"). An unknown key is a
 * SyntaxError; an unknown type -- "css" included, there are no CSS module
 * scripts here -- a TypeError, so feature tests get the honest answer.
 */
static int mod_check_attrs(JSContext *ctx, void *opaque,
			   JSValueConst attributes)
{
	JSPropertyEnum *tab = NULL;
	uint32_t len = 0, i;
	const char *type;
	int ret = 0;

	(void) opaque;
	if (!JS_IsObject(attributes)) {
		return 0;
	}
	if (JS_GetOwnPropertyNames(ctx, &tab, &len, attributes,
				   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
		return -1;
	}
	for (i = 0; i < len && ret == 0; i++) {
		const char *k = JS_AtomToCString(ctx, tab[i].atom);

		if (k == NULL) {
			ret = -1;
		} else {
			if (strcmp(k, "type") != 0) {
				JS_ThrowSyntaxError(ctx,
					"unsupported import attribute '%s'",
					k);
				ret = -1;
			}
			JS_FreeCString(ctx, k);
		}
	}
	JS_FreePropertyEnum(ctx, tab, len);
	if (ret != 0) {
		return ret;
	}
	type = mod_attr_type(ctx, attributes);
	if (type != NULL) {
		if (strcmp(type, "json") != 0) {
			JS_ThrowTypeError(ctx, "unsupported module type '%s'",
					  type);
			ret = -1;
		}
		JS_FreeCString(ctx, type);
	}
	return ret;
}

/** A JSON module's evaluation: parse its source, export it as default. */
static int mod_json_init(JSContext *ctx, JSModuleDef *m)
{
	JSAtom a = JS_GetModuleName(ctx, m);
	const char *url = JS_AtomToCString(ctx, a);
	const uint8_t *src;
	char *owned = NULL, *buf;
	size_t len = 0;
	JSValue v;

	JS_FreeAtom(ctx, a);
	if (url == NULL) {
		return -1;
	}
	src = mod_source(nsq_heap(ctx), url, &len, &owned);
	if (src == NULL) {
		JS_ThrowReferenceError(ctx, "could not load module '%s'", url);
		JS_FreeCString(ctx, url);
		return -1;
	}
	buf = mod_dupz(src, len);
	free(owned);
	if (buf == NULL) {
		JS_FreeCString(ctx, url);
		JS_ThrowOutOfMemory(ctx);
		return -1;
	}
	v = JS_ParseJSON(ctx, buf, len, url);
	free(buf);
	JS_FreeCString(ctx, url);
	if (JS_IsException(v)) {
		return -1;
	}
	return JS_SetModuleExport(ctx, m, "default", v);
}

/* ---- the loader ---- */

/** Report a module that would not compile, then put the exception back:
 * it is what the importer hands to the page's rejected promise. React 18
 * answers a failed lazy import by emptying its container, so a silent
 * failure here is a blank page with no reason in the log. */
static void mod_compile_failed(JSContext *ctx, const char *name)
{
	JSValue exc = JS_GetException(ctx);
	JSValue stack = JS_UNDEFINED;
	const char *msg = JS_ToCString(ctx, exc);
	const char *stk = NULL;

	if (JS_IsObject(exc)) {
		stack = JS_GetPropertyStr(ctx, exc, "stack");
		if (JS_IsString(stack)) {
			stk = JS_ToCString(ctx, stack);
		}
	}
	mod_log("MODFAIL %s :: %s | %s", name,
		msg != NULL ? msg : "(no message)", stk != NULL ? stk : "-");
	if (msg != NULL) {
		JS_FreeCString(ctx, msg);
	}
	if (stk != NULL) {
		JS_FreeCString(ctx, stk);
	}
	JS_FreeValue(ctx, stack);
	JS_Throw(ctx, exc);
}

/** Compile module source under name (COMPILE_ONLY: the engine links and
 * evaluates it with the graph), with its import.meta filled in. */
static JSModuleDef *mod_compile(JSContext *ctx, jsheap *heap,
				const uint8_t *src, size_t len,
				const char *name)
{
	char *fixed = NULL, *buf;
	size_t fixedlen = 0;
	JSValue compiled;
	JSModuleDef *m;
	uint64_t t0;

	/* known JIT-only idioms are rewritten first; see nsk_jsfix.c */
	fixed = nsk_jsfix_source(src, len, &fixedlen, name);
	if (fixed != NULL) {
		src = (const uint8_t *) fixed;
		len = fixedlen;
	}

	/* The bytecode disc cache first: reading beats compiling 7-10x, and
	 * a SPA's module graph is recompiled on every visit otherwise. A
	 * deserialized module is resolved like any other (by the core for an
	 * import, by mod_exec() for the entry), so a hit only needs its
	 * import.meta. A non-module value is the CLASSIC compile of this
	 * same source sharing the slot: compile. */
	compiled = nsq_jsbc_module_load(ctx, name, (const char *) src, len);
	if (JS_IsModule(compiled)) {
		m = JS_VALUE_GET_PTR(compiled);
		mod_set_meta(ctx, m, name);
		JS_FreeValue(ctx, compiled);
		mod_log("JSEXEC import-bc bytes=%" PRIsizet " name=%s", len,
			mod_tail(name));
		free(fixed);
		return m;
	}
	JS_FreeValue(ctx, compiled);

	buf = mod_dupz(src, len);
	if (buf == NULL) {
		free(fixed);
		JS_ThrowOutOfMemory(ctx);
		return NULL;
	}

	/* Each compile is its own slice of the runaway-script budget: the
	 * entry's compile pulls the whole graph through here, and a big
	 * enough bundle (chatgpt.com: 4.4 + 3.3 + 2.0 MB of chunks) ran the
	 * watchdog out on COMPILING. A compile is bounded work; a script
	 * that will not stop RUNNING is still caught. */
	if (heap != NULL) {
		nsq_reset_start_time(heap);
	}
	t0 = nsk_prof_now();
	compiled = JS_Eval(ctx, buf, len, name,
			   JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
	free(buf);
	mod_log("JSEXEC import bytes=%" PRIsizet " ms=%u name=%s", len,
		mod_ms(t0), mod_tail(name));
	if (JS_IsException(compiled)) {
		free(fixed);
		mod_compile_failed(ctx, name);
		return NULL;
	}
	/* a fresh compile goes to the disc cache for the next visit: the
	 * serialisation is synchronous, the write queued post-load */
	nsq_jsbc_module_store(ctx, name, (const char *) src, len, compiled);
	free(fixed);

	/* The runtime owns every module it is given; the handle is not a
	 * reference to keep. */
	m = JS_VALUE_GET_PTR(compiled);
	mod_set_meta(ctx, m, name);
	JS_FreeValue(ctx, compiled);
	return m;
}

/**
 * Hand the engine a module it asked for. This cannot fetch: it runs in the
 * middle of linking a graph. A miss is a specifier the static scan could not
 * see (a computed import()) or a fetch that failed, and both are honest
 * errors at the import.
 */
static JSModuleDef *mod_loader(JSContext *ctx, const char *name,
			       void *opaque, JSValueConst attributes)
{
	jsheap *heap = opaque;
	const uint8_t *src;
	char *owned = NULL;
	const char *type;
	size_t len = 0;
	JSModuleDef *m;

	/* one per import, and the engine recurses through the whole graph
	 * here: the seam that keeps a bundle's imports from becoming one
	 * network blackout */
	nsk_net_drain_maybe();

	type = mod_attr_type(ctx, attributes);
	if (type != NULL) {
		JS_FreeCString(ctx, type);
		/* mod_check_attrs() let only "json" through */
		m = JS_NewCModule(ctx, name, mod_json_init);
		if (m != NULL && JS_AddModuleExport(ctx, m, "default") < 0) {
			return NULL;
		}
		return m;
	}

	src = mod_source(heap, name, &len, &owned);
	if (src == NULL) {
		static int budget = 40;

		if (heap == NULL || heap->module_source == NULL) {
			JS_ThrowReferenceError(ctx, "no module loader for '%s'",
					       name);
			return NULL;
		}
		/* the only trace such a module leaves otherwise is a rejected
		 * import promise, which a page's retry wrapper swallows */
		if (budget > 0) {
			budget--;
			mod_log("MODMISS %s", name);
		}
		JS_ThrowReferenceError(ctx, "could not load module '%s'", name);
		return NULL;
	}
	m = mod_compile(ctx, heap, src, len, name);
	free(owned);
	return m;
}

/* ---- dynamic import of modules not yet fetched ---- */

/** Release a parked import without settling its promise (teardown only:
 * the promise dies unsettled with its document, as any pending one does). */
static void mod_import_free(JSRuntime *rt, struct nsq_module_import *imp)
{
	JS_FreeValueRT(rt, imp->resolve);
	JS_FreeValueRT(rt, imp->reject);
	free(imp->basename);
	free(imp->specifier);
	free(imp);
}

/** Point the runtime's loader at one document, unconditionally. */
static void mod_install(jsthread *thread, js_module_source_fn source,
			js_module_request_fn request,
			js_module_cancel_fn cancel, void *source_pw)
{
	jsheap *heap = thread->heap;

	/* the base belongs to whichever document owns the binding: a new
	 * owner must not resolve against the last one's */
	if (heap->module_pw != source_pw) {
		free(heap->module_base);
		heap->module_base = NULL;
	}
	heap->module_source = source;
	heap->module_request = request;
	heap->module_cancel = cancel;
	heap->module_pw = source_pw;
	heap->module_thread = thread;
	JS_SetModuleLoaderFunc2(heap->rt, mod_normalize, mod_loader,
				mod_check_attrs, heap);
	/* the loader answers from memory; this one may go and fetch */
	JS_SetModuleFetchFunc(heap->rt, mod_fetch, heap);
}

/** Bind the loader to thread and its own base. */
static void mod_bind(jsthread *thread)
{
	jsheap *heap = thread->heap;

	mod_install(thread, thread->mod_source, thread->mod_request,
		    thread->mod_cancel, thread->mod_pw);
	free(heap->module_base);
	heap->module_base = (thread->mod_base != NULL) ?
			strdup(thread->mod_base) : NULL;
}

/** Can the binding move? Not while the owner has imports parked: they are
 * resumed on heap->module_thread's binding. */
static bool mod_binding_free(jsheap *heap)
{
	return heap->module_imports == NULL &&
	       (heap->module_resuming == NULL ||
		*heap->module_resuming == NULL);
}

/**
 * Take a dynamic import the loader cannot answer for, and fetch it.
 *
 * \return 1 if this import has been taken over, 0 to let the engine try it
 *         now (nothing to fetch, or no way to fetch it)
 */
static int mod_fetch(JSContext *ctx, void *opaque, const char *basename,
		     const char *specifier, JSValueConst resolve,
		     JSValueConst reject)
{
	jsheap *heap = opaque;
	jsthread *ithread = nsq_thread(ctx);
	struct nsq_module_import *imp;
	size_t len = 0;
	char *owned = NULL;
	char *url;

	/* The import is fetched into, and parked with, whichever document
	 * holds the binding -- so that has to be the IMPORTER's. A script
	 * that creates an about:blank iframe and import()s in the same run
	 * never leaves its thread, and the iframe took the binding at
	 * creation: adobe.com's imports went into the iframe's list and
	 * were freed with it, unsettled. */
	if (ithread != NULL && ithread->mod_source != NULL &&
	    !ithread->pending_destroy && heap->module_thread != ithread &&
	    mod_binding_free(heap)) {
		mod_bind(ithread);
	}

	if (heap->module_request == NULL || heap->module_thread == NULL) {
		return 0;
	}

	/* the loader and the fetch must name the same URL */
	url = mod_normalize(ctx, basename, specifier, heap);
	if (url == NULL) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		return 0;
	}

	/* already here (statically visible, or an earlier import pulled it
	 * in, or a data: URL): the engine serves it this turn */
	if (mod_source(heap, url, &len, &owned) != NULL) {
		free(owned);
		js_free(ctx, url);
		return 0;
	}

	imp = calloc(1, sizeof(*imp));
	if (imp == NULL) {
		js_free(ctx, url);
		return 0;
	}
	imp->basename = strdup(basename);
	imp->specifier = strdup(specifier);
	imp->resolve = JS_UNDEFINED;
	imp->reject = JS_UNDEFINED;
	if (imp->basename == NULL || imp->specifier == NULL) {
		mod_import_free(heap->rt, imp);
		js_free(ctx, url);
		return 0;
	}

	mod_log("JSEXEC import-fetch name=%s", mod_tail(url));
	if (!heap->module_request(heap->module_pw, url, mod_ready, heap)) {
		/* nothing to wait for: the engine's own attempt now is both
		 * correct and a turn faster */
		mod_import_free(heap->rt, imp);
		js_free(ctx, url);
		return 0;
	}
	js_free(ctx, url);

	imp->resolve = JS_DupValue(ctx, resolve);
	imp->reject = JS_DupValue(ctx, reject);
	/* Whose import this is: the realm of the module that wrote the
	 * import(). The engine keeps one module registry per CONTEXT, and a
	 * resume anywhere else compiles the whole graph a second time --
	 * tomshardware.com got two unrelated copies of preact, and no
	 * carousel. mod_ready() resumes it here. */
	imp->thread = ithread;
	imp->next = heap->module_imports;
	heap->module_imports = imp;
	return 1;
}

/** Resume one parked import in the realm that made it. */
static void mod_resume(jsthread *owner, struct nsq_module_import *imp)
{
	jsthread *t = imp->thread;

	if (t == NULL || t->pending_destroy || t->closed) {
		t = owner;
	}
	mod_log("JSEXEC import-resume name=%s waits=%u",
		mod_tail(imp->specifier), imp->waits);
	nsq_enter_thread(t);
	JS_LoadModuleResume(t->ctx, imp->basename, imp->specifier,
			    imp->resolve, imp->reject);
	mod_import_free(t->heap->rt, imp);
	nsq_leave_thread(t);
}

/**
 * A fetch the document started for the heap has completed: resume the
 * parked imports whose modules are now readable.
 *
 * The callback says only that SOME fetch completed, not which. Resuming
 * everything on any completion makes the loader fail source that is merely
 * still in flight (chatgpt.com imports its locale chunk twice at once, and
 * both died on a sibling's completion). A fetch that FAILED never produces
 * source, and that cannot be told from "not yet" here -- so an import is
 * re-asked a bounded number of times, and then resumed to get its honest
 * error rather than hang `await import(x)` for the life of the document.
 */
static void mod_ready(void *pw)
{
	jsheap *heap = pw;
	jsthread *thread = heap->module_thread;
	struct nsq_module_import *list, **prev_resuming;

	if (thread == NULL || thread->pending_destroy) {
		/* left on the heap for the teardown path to free */
		return;
	}

	/* taken whole: a resumed module can import() again, which appends
	 * to the (now empty) heap list rather than to this one mid-walk */
	list = heap->module_imports;
	heap->module_imports = NULL;
	prev_resuming = heap->module_resuming;
	heap->module_resuming = &list;

	nsq_enter_thread(thread);
	nsq_reset_start_time(heap);

	while (list != NULL) {
		struct nsq_module_import *imp = list;
		char *url;

		list = imp->next;
		url = mod_normalize(thread->ctx, imp->basename, imp->specifier,
				    heap);
		if (url != NULL) {
			size_t len = 0;
			char *owned = NULL;
			bool have = mod_source(heap, url, &len, &owned) != NULL;

			free(owned);
			if (!have && imp->waits < 8 &&
			    heap->module_request != NULL &&
			    heap->module_request(heap->module_pw, url,
						 mod_ready, heap)) {
				/* re-asked, so the waiter is armed again */
				js_free(thread->ctx, url);
				imp->waits++;
				imp->next = heap->module_imports;
				heap->module_imports = imp;
				continue;
			}
			js_free(thread->ctx, url);
		} else {
			JS_FreeValue(thread->ctx,
				     JS_GetException(thread->ctx));
		}
		mod_resume(thread, imp);
	}

	heap->module_resuming = prev_resuming;
	nsq_leave_thread(thread);
}

/** Drop the parked imports of one thread, from list *pp. */
static void mod_drop_from(JSRuntime *rt, struct nsq_module_import **pp,
			  jsthread *thread)
{
	while (*pp != NULL) {
		struct nsq_module_import *imp = *pp;

		if (thread == NULL || imp->thread == thread) {
			*pp = imp->next;
			mod_import_free(rt, imp);
		} else {
			pp = &imp->next;
		}
	}
}

/* exported to qjs_exec.c */
void nsq_module_drop_thread(jsheap *heap, jsthread *thread)
{
	if (heap == NULL || thread == NULL) {
		return;
	}

	if (heap->module_thread != thread) {
		/* Its own imports only: their resolving functions and the
		 * modules they would build belong to its realm. The resume in
		 * progress holds the rest of its list off the heap; an import
		 * of this thread left there would resume into a shut
		 * window. */
		mod_drop_from(heap->rt, &heap->module_imports, thread);
		if (heap->module_resuming != NULL) {
			mod_drop_from(heap->rt, heap->module_resuming, thread);
		}
		return;
	}

	/* The owner of the binding takes everything with it. Called while
	 * the html_content behind module_pw is still alive (js_closethread
	 * runs from html_destroy), so the cancel still reaches it. */
	if (heap->module_cancel != NULL) {
		heap->module_cancel(heap->module_pw, heap);
	}
	mod_drop_from(heap->rt, &heap->module_imports, NULL);
	if (heap->module_resuming != NULL) {
		mod_drop_from(heap->rt, heap->module_resuming, NULL);
	}

	/* module_pw is this document, and the heap outlives it: the next
	 * document may never run a module, yet a dynamic import() from its
	 * classic scripts still reaches the loader. */
	heap->module_source = NULL;
	heap->module_request = NULL;
	heap->module_cancel = NULL;
	heap->module_thread = NULL;
	heap->module_pw = NULL;
	free(heap->module_base);
	heap->module_base = NULL;
}

/* exported to qjs_exec.c: on an outermost enter */
void nsq_module_follow(jsthread *thread)
{
	/* Every document binds the loader to itself when its thread is made
	 * -- an about:blank ad iframe included -- and the iframe's teardown
	 * then cleared it under the main document (adobe.com: "no module
	 * loader" six iframes in). So the binding follows the thread about
	 * to run: cheap when it is already ours, refused only while another
	 * owner has imports parked. */
	if (thread->mod_source != NULL &&
	    thread->heap->module_thread != thread &&
	    mod_binding_free(thread->heap)) {
		mod_bind(thread);
	}
}

/* exported interface documented in js.h */
void js_module_set_map(jsthread *thread, js_module_map_fn map)
{
	if (thread == NULL || thread->heap == NULL) {
		return;
	}
	thread->heap->module_map = map;
}

/* exported interface documented in js.h */
void js_module_set_hooks(jsthread *thread, js_module_source_fn source,
			 js_module_request_fn request,
			 js_module_cancel_fn cancel, void *source_pw,
			 const char *base)
{
	jsheap *heap;

	if (thread == NULL || thread->heap == NULL) {
		return;
	}
	heap = thread->heap;

	/* the thread's own copy, for nsq_module_follow() to put back */
	thread->mod_source = source;
	thread->mod_request = request;
	thread->mod_cancel = cancel;
	thread->mod_pw = source_pw;
	free(thread->mod_base);
	thread->mod_base = (base != NULL) ? strdup(base) : NULL;

	/* The document about to run script takes the binding: it is where
	 * imports fetch into and whose realm runs them. A heap outlives its
	 * documents, so the previous page usually still holds it (ebay.com's
	 * bundles ran in the realm of the about:welcome behind them, writing
	 * its storage with origin null). Not from an owner with imports
	 * parked: they resume on its binding. */
	if (heap->module_source != NULL && heap->module_pw != source_pw &&
	    !mod_binding_free(heap)) {
		return;
	}
	mod_bind(thread);
}

/* ---- module scripts ---- */

/** Compile, link and evaluate one module script; see js_exec_module(). */
static bool mod_exec(jsthread *thread, const uint8_t *txt, size_t txtlen,
		     const char *name, js_module_source_fn source,
		     js_module_request_fn request, js_module_cancel_fn cancel,
		     void *source_pw)
{
	JSContext *ctx = thread->ctx;
	jsheap *heap = thread->heap;
	JSModuleDef *m;
	JSValue result;
	uint64_t t_begin, t_inst, t_run;
	unsigned ms_inst = 0, ms_ev = 0;
	bool ret = false;

	if (name == NULL) {
		name = "?unknown module?";
	}

	/* Re-bound per evaluation, unconditionally: this module's imports
	 * resolve against THIS document, whatever a frame sharing the heap
	 * bound since. Its own hooks go with it, so the binding can come
	 * back here after a frame took it. */
	if (thread->mod_source == NULL) {
		thread->mod_source = source;
		thread->mod_request = request;
		thread->mod_cancel = cancel;
		thread->mod_pw = source_pw;
	}
	mod_install(thread, source, request, cancel, source_pw);
	if (heap->module_base == NULL && thread->mod_base != NULL) {
		heap->module_base = strdup(thread->mod_base);
	}

	t_begin = nsk_prof_now();
	mod_log("JSEXEC begin mode=module bytes=%" PRIsizet " name=%s",
		txtlen, mod_tail(name));

	/* Compile first and evaluate second, so import.meta is filled in
	 * between: the entry module never goes through the loader. */
	m = mod_compile(ctx, heap, txt, txtlen, name);
	/* A compile resolved its imports already; an entry read from the
	 * bytecode cache has not (no-op for the former). */
	if (m != NULL &&
	    JS_ResolveModule(ctx, JS_MKPTR(JS_TAG_MODULE, m)) < 0) {
		m = NULL;
	}
	nsk_net_drain_maybe();
	if (m == NULL) {
		nsq_report_exception(ctx, "Failed to compile module");
		goto done;
	}

	/* the bodies are a new unit of work with their own budget */
	nsq_reset_start_time(heap);
	t_inst = nsk_prof_now();
	/* consumes the module and hands back its evaluation promise */
	result = JS_EvalFunction(ctx, JS_DupValue(ctx,
			JS_MKPTR(JS_TAG_MODULE, m)));
	ms_inst = mod_ms(t_inst);
	ms_ev = (unsigned) (nsk_qjs_evalfn_eval_ns / 1000000u);
	if (ms_inst > 0) {
		mod_log("JSEXEC modphase cre=%u lnk=%u ev=%u "
			"(lnk: res=%u ini=%u mods=%u) name=%s",
			(unsigned) (nsk_qjs_evalfn_create_ns / 1000000u),
			(unsigned) (nsk_qjs_evalfn_link_ns / 1000000u),
			ms_ev,
			(unsigned) (nsk_qjs_link_resolve_ns / 1000000u),
			(unsigned) (nsk_qjs_link_init_ns / 1000000u),
			nsk_qjs_link_modules, mod_tail(name));
	}
	nsk_net_drain_maybe();
	nsq_reset_start_time(heap);
	t_run = nsk_prof_now();

	if (JS_IsException(result)) {
		/* a link failure: an import that would not compile or
		 * resolved to nothing, before any of the graph ran */
		nsq_report_exception(ctx, "Failed to evaluate module");
	} else {
		/* Evaluation is asynchronous: the graph runs in the job pump.
		 * Pump it here, so a module that throws is reported against
		 * its own script rather than later as a bare rejection. */
		nsq_run_jobs(thread);
		if (JS_PromiseState(ctx, result) == JS_PROMISE_REJECTED) {
			JS_Throw(ctx, JS_PromiseResult(ctx, result));
			nsq_report_exception(ctx, "Uncaught error in module");
		} else {
			ret = true;
		}
	}
	JS_FreeValue(ctx, result);

	{
		unsigned whole = (unsigned) ((t_run - t_begin) / 1000000u);

		mod_log("JSEXEC end mode=module prep_ms=%u eval_ms=%u "
			"jobs_ms=%u ok=%d name=%s",
			whole > ms_ev ? whole - ms_ev : 0, ms_ev,
			mod_ms(t_run), ret ? 1 : 0, mod_tail(name));
	}
done:
	return ret;
}

/* exported interface documented in js.h */
bool js_exec_module(jsthread *thread, const uint8_t *txt, size_t txtlen,
		    const char *name, js_module_source_fn source,
		    js_module_request_fn request, js_module_cancel_fn cancel,
		    void *source_pw)
{
	uint64_t t0;
	bool ret;
	int ph;

	if (thread == NULL || txt == NULL || txtlen == 0 ||
	    thread->pending_destroy) {
		return false;
	}
	t0 = nsk_prof_begin();
	nsk_activity("Running scripts");
	/* the whole of it -- link, evaluate, job drain -- is JS-phase time,
	 * as for a classic script (tv.apple.com otherwise reported 26 s of
	 * "download" that was module evaluation) */
	ph = nsk_load_enter(NSK_LOAD_JS);
	nsq_enter_thread(thread);
	ret = mod_exec(thread, txt, txtlen, name, source, request, cancel,
		       source_pw);
	nsq_leave_thread(thread);
	nsk_load_leave(ph);
	nsk_prof_end(NSK_PROF_JS, t0);
	return ret;
}
