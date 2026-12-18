/* Does a per-document realm actually go away?
 *
 * The port keeps every navigated-away document's JSContext alive: only
 * duk_destroy_heap() ever calls JS_FreeContext, so on youtube search a reload
 * left funcs 62k -> 122k and malloc 111MB -> 205MB, and each GC went from
 * 71ms to 1435ms. This reproduces the shape -- a "heap" context plus a
 * per-document child context that compiles a big script -- and measures the
 * runtime after each of the three things the port does or could do:
 *
 *   strip   : delete every own property of the child's global, GC twice
 *             (what duk_compat_release_thread does today)
 *   free    : the same, then JS_FreeContext on the child
 *
 * Usage: realmleak.exe [docs]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

static void report(JSRuntime *rt, const char *what)
{
	JSMemoryUsage mu;

	JS_ComputeMemoryUsage(rt, &mu);
	printf("%-22s objs=%-8lld funcs=%-6lld code=%-7lldK malloc=%lldK\n",
	       what, (long long) mu.obj_count, (long long) mu.js_func_count,
	       (long long) (mu.js_func_code_size >> 10),
	       (long long) (mu.malloc_size >> 10));
}

/* A stand-in for a page bundle: many top-level functions, so js_func_count
 * moves the way kevlar's does. */
static char *make_script(int nfuncs)
{
	size_t cap = (size_t) nfuncs * 90 + 256;
	char *s = malloc(cap);
	size_t at = 0;
	int i;

	at += snprintf(s + at, cap - at, "var reg = [];\n");
	for (i = 0; i < nfuncs; i++) {
		at += snprintf(s + at, cap - at,
			"function f%d(a,b){return a+b+%d;}\nreg.push(f%d);\n",
			i, i, i);
	}
	return s;
}

static void strip_global(JSContext *ctx)
{
	JSValue g = JS_GetGlobalObject(ctx);
	JSPropertyEnum *props = NULL;
	uint32_t n = 0, i;

	if (JS_GetOwnPropertyNames(ctx, &props, &n, g,
			JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK |
			JS_GPN_PRIVATE_MASK) == 0) {
		for (i = 0; i < n; i++)
			JS_DeleteProperty(ctx, g, props[i].atom, 0);
		JS_FreePropertyEnum(ctx, props, n);
	}
	JS_FreeValue(ctx, g);
}

int main(int argc, char **argv)
{
	int docs = argc > 1 ? atoi(argv[1]) : 3;
	int mode_free = argc > 2 ? atoi(argv[2]) : 0;
	JSRuntime *rt = JS_NewRuntime();
	JSContext *heap = JS_NewContext(rt);	/* the port's root context */
	char *src = make_script(4000);
	int d;

	printf("mode = %s\n", mode_free ? "strip + JS_FreeContext" : "strip only");
	report(rt, "baseline");

	for (d = 0; d < docs; d++) {
		JSContext *doc = JS_NewContext(rt);
		JSValue v;
		char label[64];

		v = JS_Eval(doc, src, strlen(src), "bundle.js",
			    JS_EVAL_TYPE_GLOBAL);
		JS_FreeValue(doc, v);

		snprintf(label, sizeof label, "doc %d loaded", d);
		report(rt, label);

		strip_global(doc);
		JS_RunGC(rt);
		JS_RunGC(rt);
		if (mode_free)
			JS_FreeContext(doc);

		snprintf(label, sizeof label, "doc %d released", d);
		report(rt, label);
	}

	free(src);
	(void) heap;
	return 0;
}
