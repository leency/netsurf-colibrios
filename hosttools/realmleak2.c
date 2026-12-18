/* Round 2: what actually keeps a per-document realm alive?
 *
 * realmleak.c showed that strip + JS_FreeContext reclaims everything -- but
 * on the device it reclaims nothing (funcs still 62k -> 122k over one
 * reload), so something in the port roots the old document's functions.
 * Every compiled function holds its realm (quickjs.c: b->realm =
 * JS_DupContext(ctx)), so ONE surviving function is enough to pin the whole
 * context. Each variant below adds one plausible rooting and reports how many
 * functions are still alive after each document is released.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

static void emit(const char *s) { printf("      %s", s); }

static long long funcs(JSRuntime *rt)
{
	JSMemoryUsage mu;

	JS_ComputeMemoryUsage(rt, &mu);
	return (long long) mu.js_func_count;
}

static char *make_script(int n)
{
	size_t cap = (size_t) n * 90 + 256;
	char *s = malloc(cap);
	size_t at = snprintf(s, cap, "var reg=[];\n");
	int i;

	for (i = 0; i < n; i++) {
		at += snprintf(s + at, cap - at,
			"function f%d(a){return a+%d;}\nreg.push(f%d);\n",
			i, i, i);
	}
	return s;
}

static void strip(JSContext *ctx)
{
	JSValue g = JS_GetGlobalObject(ctx);
	JSPropertyEnum *p = NULL;
	uint32_t n = 0, i;

	if (JS_GetOwnPropertyNames(ctx, &p, &n, g,
			JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK |
			JS_GPN_PRIVATE_MASK) == 0) {
		for (i = 0; i < n; i++) {
			JS_DeleteProperty(ctx, g, p[i].atom, 0);
		}
		JS_FreePropertyEnum(ctx, p, n);
	}
	JS_FreeValue(ctx, g);
}

/* 0 nothing, 1 one function parked on the HEAP realm's global,
 * 2 an undrained promise job, 3 one function held in a C variable */
static int want_surv;

static void run(int variant, const char *label)
{
	JSRuntime *rt = JS_NewRuntime();
	JSContext *heap = JS_NewContext(rt);
	char *src = make_script(4000);
	JSValue kept = JS_UNDEFINED;
	JSContext *keptctx = NULL;
	int d;

	printf("%-32s ", label);
	fflush(stdout);

	for (d = 0; d < 3; d++) {
		JSContext *doc = JS_NewContext(rt);
		JSValue v;

		v = JS_Eval(doc, src, strlen(src), "b.js", JS_EVAL_TYPE_GLOBAL);
		JS_FreeValue(doc, v);

		if (variant == 5) {
			/* let/const/class at global scope do NOT live on the
			 * global object -- they are in ctx->global_var_obj,
			 * which JS_GetOwnPropertyNames(global) cannot see and
			 * JS_DeleteProperty cannot reach. */
			const char *L = "let keep = f0;";

			v = JS_Eval(doc, L, strlen(L), "l.js",
				    JS_EVAL_TYPE_GLOBAL);
			JS_FreeValue(doc, v);
		}

		if (variant == 1 || variant == 3) {
			JSValue g = JS_GetGlobalObject(doc);
			JSValue f = JS_GetPropertyStr(doc, g, "f0");

			if (variant == 1) {
				JSValue hg = JS_GetGlobalObject(heap);

				JS_SetPropertyStr(heap, hg, "held",
						  JS_DupValue(doc, f));
				JS_FreeValue(heap, hg);
			} else {
				if (keptctx != NULL) {
					JS_FreeValue(keptctx, kept);
				}
				kept = JS_DupValue(doc, f);
				keptctx = heap;
			}
			JS_FreeValue(doc, f);
			JS_FreeValue(doc, g);
		}
		if (variant == 2 || variant == 4) {
			const char *j =
			  "Promise.resolve().then(function(){return f0(1);});";

			v = JS_Eval(doc, j, strlen(j), "j.js",
				    JS_EVAL_TYPE_GLOBAL);
			JS_FreeValue(doc, v);
			/* jobs deliberately NOT drained */
		}

		strip(doc);
		if (want_surv) {
			JS_RunGC(rt);
			JS_DumpRealmSurvivors(rt, doc, emit);
		}
		if (variant == 4) {
			JS_FreePendingJobs(rt, doc);
		}
		JS_RunGC(rt);
		JS_RunGC(rt);
		JS_FreeContext(doc);
		printf("%lld ", funcs(rt));
		fflush(stdout);
	}
	printf("\n");
	free(src);
}

int main(void)
{
	want_surv = getenv("SURV") != NULL;
	printf("functions alive after releasing each of 3 documents"
	       " (4000 each):\n");
	run(0, "  nothing held");
	run(3, "  one func held in C");
	run(1, "  one func on the HEAP global");
	run(2, "  undrained promise job");
	run(4, "  undrained job + FreePendingJobs");
	run(5, "  a global `let` holds a function");
	return 0;
}
