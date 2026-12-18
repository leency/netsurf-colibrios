/* Host harness: ES-module bytecode round-trip, the way dukky will use it.
 *
 * Proves, against the same quickjs-ng the browser links, that:
 *   1. a module compiled with JS_EVAL_TYPE_MODULE|COMPILE_ONLY survives
 *      JS_WriteObject(BYTECODE) -> JS_ReadObject in a FRESH runtime;
 *   2. a module RETURNED FROM THE LOADER as deserialized bytecode gets
 *      resolved recursively by the core (deps of deps load too);
 *   3. import.meta.url set via the module def pointer works on a
 *      deserialized module;
 *   4. the entry module needs JS_ResolveModule before JS_EvalFunction
 *      (the qjsc pattern), and evaluation produces the right exports;
 *   5. a MIXED graph -- entry from bytecode, one dep from bytecode, one
 *      dep compiled from source -- links.
 *
 * Build & run: ./build-modbc.sh && ./modbc.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "quickjs.h"

/* The vendored quickjs-ng logs through NetSurf's nsk_log; swallow it. */
void nsk_log(const char *msg);
void nsk_log(const char *msg)
{
	(void) msg;
}

static int fails;

static void chk(int ok, const char *what)
{
	printf("%-60s %s\n", what, ok ? "ok" : "FAIL");
	if (!ok)
		fails++;
}

/* --- sources ------------------------------------------------------- */

static const char SRC_LEAF[] =
	"export const leaf = 7;\n"
	"export function twice(x) { return 2 * x; }\n";

static const char SRC_MID[] =
	"import { leaf, twice } from 'https://x.test/leaf.js';\n"
	"export const mid = twice(leaf) + 1;\n"	/* 15 */
	"export const whoami = import.meta.url;\n";

static const char SRC_MAIN[] =
	"import { mid, whoami } from 'https://x.test/mid.js';\n"
	"globalThis.RESULT = mid;\n"
	"globalThis.META = whoami;\n"
	"globalThis.MYMETA = import.meta.url;\n";

/* --- bytecode blobs made in runtime 1 ------------------------------ */

struct blob {
	const char *url;
	const char *src;	/* fallback: loader compiles from source */
	uint8_t *bc;
	size_t bc_len;
};

static struct blob blobs[3] = {
	{ "https://x.test/leaf.js", SRC_LEAF, NULL, 0 },
	{ "https://x.test/mid.js",  SRC_MID,  NULL, 0 },
	{ "https://x.test/main.js", SRC_MAIN, NULL, 0 },
};

static void set_meta(JSContext *ctx, JSValue mod_val, const char *url)
{
	/* the dukky way: import.meta object off the module value */
	JSValue meta = JS_GetImportMeta(ctx, JS_VALUE_GET_PTR(mod_val));

	if (JS_IsException(meta))
		return;
	JS_DefinePropertyValueStr(ctx, meta, "url",
				  JS_NewString(ctx, url),
				  JS_PROP_C_W_E);
	JS_FreeValue(ctx, meta);
}

/* loader for runtime 2: serves bytecode where told to, source otherwise */
static int serve_bc_mask;	/* bit i: serve blobs[i] from bytecode */

static JSModuleDef *loader(JSContext *ctx, const char *name, void *opaque)
{
	int i;

	(void) opaque;
	for (i = 0; i < 3; i++) {
		JSValue v;
		JSModuleDef *m;

		if (strcmp(blobs[i].url, name) != 0)
			continue;

		if ((serve_bc_mask & (1 << i)) && blobs[i].bc != NULL) {
			v = JS_ReadObject(ctx, blobs[i].bc, blobs[i].bc_len,
					  JS_READ_OBJ_BYTECODE);
			if (JS_IsException(v))
				return NULL;
			if (!JS_IsModule(v)) {
				JS_FreeValue(ctx, v);
				return NULL;
			}
		} else {
			v = JS_Eval(ctx, blobs[i].src, strlen(blobs[i].src),
				    name, JS_EVAL_TYPE_MODULE |
					  JS_EVAL_FLAG_COMPILE_ONLY);
			if (JS_IsException(v))
				return NULL;
		}

		m = JS_VALUE_GET_PTR(v);
		set_meta(ctx, v, name);
		JS_FreeValue(ctx, v);
		return m;
	}
	return NULL;
}

static char *get_global_str(JSContext *ctx, const char *name)
{
	JSValue g = JS_GetGlobalObject(ctx);
	JSValue v = JS_GetPropertyStr(ctx, g, name);
	const char *s = JS_ToCString(ctx, v);
	char *ret = s != NULL ? strdup(s) : NULL;

	if (s != NULL)
		JS_FreeCString(ctx, s);
	JS_FreeValue(ctx, v);
	JS_FreeValue(ctx, g);
	return ret;
}

static int get_global_int(JSContext *ctx, const char *name)
{
	JSValue g = JS_GetGlobalObject(ctx);
	JSValue v = JS_GetPropertyStr(ctx, g, name);
	int32_t out = -1;

	JS_ToInt32(ctx, &out, v);
	JS_FreeValue(ctx, v);
	JS_FreeValue(ctx, g);
	return out;
}

static void pump(JSContext *ctx)
{
	JSContext *pctx;

	while (JS_ExecutePendingJob(JS_GetRuntime(ctx), &pctx) > 0)
		;
}

/* run the graph in a fresh runtime with the given bytecode mask;
 * entry from bytecode iff (mask & 4) */
static void run_graph(const char *label, int mask)
{
	JSRuntime *rt = JS_NewRuntime();
	JSContext *ctx = JS_NewContext(rt);
	JSValue entry, res;
	char what[128];

	serve_bc_mask = mask;
	JS_SetModuleLoaderFunc(rt, NULL, loader, NULL);

	if (mask & 4) {
		entry = JS_ReadObject(ctx, blobs[2].bc, blobs[2].bc_len,
				      JS_READ_OBJ_BYTECODE);
		snprintf(what, sizeof(what), "%s: entry ReadObject", label);
		chk(!JS_IsException(entry) && JS_IsModule(entry), what);
		if (!JS_IsException(entry)) {
			snprintf(what, sizeof(what),
				 "%s: JS_ResolveModule", label);
			chk(JS_ResolveModule(ctx, entry) >= 0, what);
		}
	} else {
		entry = JS_Eval(ctx, blobs[2].src, strlen(blobs[2].src),
				blobs[2].url, JS_EVAL_TYPE_MODULE |
					      JS_EVAL_FLAG_COMPILE_ONLY);
		snprintf(what, sizeof(what), "%s: entry compile", label);
		chk(!JS_IsException(entry), what);
	}

	set_meta(ctx, entry, blobs[2].url);
	res = JS_EvalFunction(ctx, entry);
	pump(ctx);

	snprintf(what, sizeof(what), "%s: evaluation", label);
	chk(!JS_IsException(res) &&
	    JS_PromiseState(ctx, res) != JS_PROMISE_REJECTED, what);
	if (JS_IsException(res)) {
		JSValue exc = JS_GetException(ctx);
		const char *msg = JS_ToCString(ctx, exc);

		printf("    exception: %s\n", msg ? msg : "?");
		if (msg)
			JS_FreeCString(ctx, msg);
		JS_FreeValue(ctx, exc);
	}
	JS_FreeValue(ctx, res);

	snprintf(what, sizeof(what), "%s: RESULT == 15", label);
	chk(get_global_int(ctx, "RESULT") == 15, what);

	{
		char *meta = get_global_str(ctx, "META");
		char *mymeta = get_global_str(ctx, "MYMETA");

		snprintf(what, sizeof(what), "%s: dep import.meta.url", label);
		chk(meta != NULL &&
		    strcmp(meta, "https://x.test/mid.js") == 0, what);
		snprintf(what, sizeof(what),
			 "%s: entry import.meta.url", label);
		chk(mymeta != NULL &&
		    strcmp(mymeta, "https://x.test/main.js") == 0, what);
		free(meta);
		free(mymeta);
	}

	JS_FreeContext(ctx);
	JS_FreeRuntime(rt);
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);

	/* ---- runtime 1: compile everything, write bytecode ---- */
	{
		JSRuntime *rt = JS_NewRuntime();
		JSContext *ctx = JS_NewContext(rt);
		int i;

		/* compile each module standalone (deps unresolved), the way
		 * dukky_module_loader compiles one fetched file at a time */
		for (i = 0; i < 3; i++) {
			JSValue v = JS_Eval(ctx, blobs[i].src,
					    strlen(blobs[i].src),
					    blobs[i].url,
					    JS_EVAL_TYPE_MODULE |
					    JS_EVAL_FLAG_COMPILE_ONLY);
			char what[128];

			snprintf(what, sizeof(what), "compile %s",
				 blobs[i].url);
			chk(!JS_IsException(v), what);

			blobs[i].bc = JS_WriteObject(ctx, &blobs[i].bc_len, v,
						     JS_WRITE_OBJ_BYTECODE);
			snprintf(what, sizeof(what),
				 "WriteObject %s (%u bytes)", blobs[i].url,
				 (unsigned) blobs[i].bc_len);
			chk(blobs[i].bc != NULL && blobs[i].bc_len > 0, what);
			if (blobs[i].bc != NULL) {
				/* the blob must outlive this runtime: copy
				 * out of the js allocator */
				uint8_t *copy = malloc(blobs[i].bc_len);

				printf("    first bytes: %02x %02x %02x\n",
				       blobs[i].bc[0], blobs[i].bc[1],
				       blobs[i].bc[2]);
				memcpy(copy, blobs[i].bc, blobs[i].bc_len);
				js_free(ctx, blobs[i].bc);
				blobs[i].bc = copy;
			}
			JS_FreeValue(ctx, v);
		}
		JS_FreeContext(ctx);
		JS_FreeRuntime(rt);
	}

	/* a classic script's bytecode must be tellable from a module's */
	{
		JSRuntime *rt = JS_NewRuntime();
		JSContext *ctx = JS_NewContext(rt);
		const char *classic = "1 + 1;";
		JSValue v = JS_Eval(ctx, classic, strlen(classic), "c.js",
				    JS_EVAL_TYPE_GLOBAL |
				    JS_EVAL_FLAG_COMPILE_ONLY);
		size_t blen = 0;
		uint8_t *b = JS_WriteObject(ctx, &blen, v,
					    JS_WRITE_OBJ_BYTECODE);
		JSValue back = JS_ReadObject(ctx, b, blen,
					     JS_READ_OBJ_BYTECODE);
		JSValue modback = JS_ReadObject(ctx, blobs[0].bc,
						blobs[0].bc_len,
						JS_READ_OBJ_BYTECODE);

		chk(!JS_IsModule(back), "classic bytecode: !JS_IsModule");
		chk(JS_IsModule(modback), "module bytecode: JS_IsModule");
		if (JS_IsException(modback)) {
			JSValue exc = JS_GetException(ctx);
			const char *msg = JS_ToCString(ctx, exc);

			printf("    modback exception: %s\n",
			       msg ? msg : "?");
			if (msg)
				JS_FreeCString(ctx, msg);
			JS_FreeValue(ctx, exc);
		} else {
			printf("    modback tag=%d\n",
			       (int) JS_VALUE_GET_TAG(modback));
		}
		JS_FreeValue(ctx, modback);
		JS_FreeValue(ctx, back);
		JS_FreeValue(ctx, v);
		js_free(ctx, b);
		JS_FreeContext(ctx);
		JS_FreeRuntime(rt);
	}

	/* ---- fresh runtimes: every serving combination ---- */
	run_graph("all from source   ", 0);
	run_graph("deps from bytecode", 3);
	run_graph("all from bytecode ", 7);
	run_graph("mixed (mid src)   ", 5);
	run_graph("entry-only bc     ", 4);

	printf(fails ? "\nFAILED (%d)\n" : "\nPASS\n", fails);
	return fails != 0;
}
