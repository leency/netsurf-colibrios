/* Host harness for the WebAssembly binding (js_wasm.c over wasm3).
 *
 * qjstest.c with two additions: nsk_wasm_install() runs against the fresh
 * context, and the script gets readbin(path) -> ArrayBuffer so a .wasm
 * fixture can be loaded from disk (the browser build gets its bytes from
 * fetch; the harness has no fetch).
 *
 * The script also gets gc(), which forces a full collection: the Table
 * refcount and the Instance/Table reference graph are only interesting
 * once something has actually been collected.
 *
 * Usage: wasmtest.exe <script.js>
 * Built by build-wasmtest.sh with mingw-w64 gcc (NOT tcc -- see qjstest).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "quickjs.h"

void nsk_wasm_install(JSContext *ctx);

static char *slurp(const char *path, size_t *plen)
{
	FILE *f = fopen(path, "rb");
	char *buf;
	long n;

	if (f == NULL) {
		fprintf(stderr, "wasmtest: cannot open %s\n", path);
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(n + 1);
	if (buf == NULL) {
		fclose(f);
		return NULL;
	}
	if (fread(buf, 1, n, f) != (size_t)n) {
		fclose(f);
		free(buf);
		return NULL;
	}
	buf[n] = '\0';
	fclose(f);
	*plen = (size_t)n;
	return buf;
}

static void report_exception(JSContext *ctx, const char *what)
{
	JSValue exc = JS_GetException(ctx);
	const char *msg = JS_ToCString(ctx, exc);
	JSValue stack;

	printf("%s: %s\n", what, msg ? msg : "(unprintable)");
	JS_FreeCString(ctx, msg);

	stack = JS_GetPropertyStr(ctx, exc, "stack");
	if (!JS_IsUndefined(stack)) {
		const char *s = JS_ToCString(ctx, stack);
		if (s != NULL && *s != '\0')
			printf("%s", s);
		JS_FreeCString(ctx, s);
	}
	JS_FreeValue(ctx, stack);
	JS_FreeValue(ctx, exc);
}

static JSValue js_print(JSContext *ctx, JSValueConst this_val,
			int argc, JSValueConst *argv)
{
	int i;

	for (i = 0; i < argc; i++) {
		const char *s = JS_ToCString(ctx, argv[i]);
		printf("%s%s", i ? " " : "", s ? s : "(unprintable)");
		JS_FreeCString(ctx, s);
	}
	printf("\n");
	return JS_UNDEFINED;
}

static JSValue js_readbin(JSContext *ctx, JSValueConst this_val,
			  int argc, JSValueConst *argv)
{
	const char *path;
	char *buf;
	size_t len;
	JSValue ab;

	if (argc < 1 || (path = JS_ToCString(ctx, argv[0])) == NULL)
		return JS_ThrowTypeError(ctx, "readbin(path)");
	buf = slurp(path, &len);
	JS_FreeCString(ctx, path);
	if (buf == NULL)
		return JS_ThrowTypeError(ctx, "readbin: cannot read file");
	ab = JS_NewArrayBufferCopy(ctx, (uint8_t *)buf, len);
	free(buf);
	return ab;
}

static JSValue js_gc(JSContext *ctx, JSValueConst this_val,
		     int argc, JSValueConst *argv)
{
	(void)this_val;
	(void)argc;
	(void)argv;
	JS_RunGC(JS_GetRuntime(ctx));
	return JS_UNDEFINED;
}

static int drain_jobs(JSRuntime *rt)
{
	JSContext *jctx;
	int r;

	while ((r = JS_ExecutePendingJob(rt, &jctx)) > 0)
		/* keep going */;
	if (r < 0) {
		report_exception(jctx, "JOB EXCEPTION");
		return -1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	JSRuntime *rt;
	JSContext *ctx;
	JSValue global, val;
	char *src;
	size_t srclen;
	int rc = 0;

	if (argc < 2) {
		fprintf(stderr, "usage: wasmtest <script.js>\n");
		return 2;
	}

	src = slurp(argv[1], &srclen);
	if (src == NULL)
		return 1;

	rt = JS_NewRuntime();
	ctx = JS_NewContext(rt);

	global = JS_GetGlobalObject(ctx);
	JS_SetPropertyStr(ctx, global, "print",
			  JS_NewCFunction(ctx, js_print, "print", 1));
	JS_SetPropertyStr(ctx, global, "readbin",
			  JS_NewCFunction(ctx, js_readbin, "readbin", 1));
	JS_SetPropertyStr(ctx, global, "gc",
			  JS_NewCFunction(ctx, js_gc, "gc", 0));
	JS_FreeValue(ctx, global);

	nsk_wasm_install(ctx);

	val = JS_Eval(ctx, src, srclen, argv[1], JS_EVAL_TYPE_GLOBAL);
	if (JS_IsException(val)) {
		report_exception(ctx, "EXCEPTION");
		rc = 1;
	}
	JS_FreeValue(ctx, val);
	if (drain_jobs(rt) != 0)
		rc = 1;

	free(src);
	JS_FreeContext(ctx);
	JS_FreeRuntime(rt);
	return rc;
}
