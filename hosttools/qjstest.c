/* QuickJS host harness for the NetSurf/ColibriOS port.
 *
 * Runs a JS file through QuickJS on the HOST, so engine behaviour can be
 * checked without booting ColibriOS. Built by build-qjstest.sh with mingw-w64
 * gcc -- NOT with tcc, which miscompiles QuickJS (see fetch-mingw.sh).
 *
 * Usage:
 *   qjstest.exe [-c] <script.js> [check.js]
 *
 *   -c        compile only; report syntax errors without executing. Used to
 *             tell "the engine cannot parse this" apart from "it parsed but
 *             threw", which is the whole difference between Duktape and
 *             QuickJS for modern sites.
 *   -b        compile, write the bytecode out and read it back, then run
 *             that -- the trip the browser's on-disk bytecode cache makes
 *             (duk_compat.c, nsk_jsbc_*), so a test can prove a script
 *             behaves the same from the cache as from source.
 *   check.js  optional second script, evaluated only after the microtask queue
 *             has fully drained. Needed because an async handler in the first
 *             script has not settled when its top level returns -- assertions
 *             placed there would read stale values.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

/* quickjs.c carries NetSurf's own patches, and one of them (the clock ratchet
 * in js__now_ms) logs through NetSurf's nsk_log(). Nothing of NetSurf is
 * linked into this harness, so the build broke on an undefined reference --
 * with the failure landing on whoever next ran build-qjstest.sh rather than on
 * whoever added the call. A sink keeps the harness buildable.
 *
 * It prints rather than discards: the engine's own diagnostics go through
 * nsk_log (JSNAFN names the callee and receiver of a failed method call,
 * for one), and those are worth asserting on from the host -- see
 * hosttools/nafn.js. Prefixed so a test can tell engine output from the
 * script's own console.log. */
void nsk_log(const char *msg);
void nsk_log(const char *msg)
{
	fputs("[log] ", stdout);
	fputs(msg, stdout);
	fflush(stdout);
}

static char *slurp(const char *path, size_t *plen)
{
	FILE *f = fopen(path, "rb");
	char *buf;
	long n;

	if (f == NULL) {
		fprintf(stderr, "qjstest: cannot open %s\n", path);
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

/* Report an exception the way a browser console would: message plus stack, so
 * a failing test says where it failed rather than just that it did. */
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

/* Run every queued microtask. Returns 0 on success, -1 if a job threw. */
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
	bool compile_only = false, via_bytecode = false;
	int argi = 1;
	JSRuntime *rt;
	JSContext *ctx;
	JSValue global, val;
	char *src;
	size_t srclen;
	int rc = 0;

	if (argi < argc && strcmp(argv[argi], "-c") == 0) {
		compile_only = true;
		argi++;
	} else if (argi < argc && strcmp(argv[argi], "-b") == 0) {
		via_bytecode = true;
		argi++;
	}
	if (argi >= argc) {
		fprintf(stderr, "usage: qjstest [-c|-b] <script.js> [check.js]\n");
		return 2;
	}

	src = slurp(argv[argi], &srclen);
	if (src == NULL)
		return 1;

	rt = JS_NewRuntime();
	ctx = JS_NewContext(rt);

	global = JS_GetGlobalObject(ctx);
	JS_SetPropertyStr(ctx, global, "print",
			  JS_NewCFunction(ctx, js_print, "print", 1));
	JS_FreeValue(ctx, global);

	val = JS_Eval(ctx, src, srclen, argv[argi],
		      (compile_only || via_bytecode) ? JS_EVAL_FLAG_COMPILE_ONLY
						     : JS_EVAL_TYPE_GLOBAL);
	if (via_bytecode && !JS_IsException(val)) {
		size_t bclen;
		uint8_t *bc = JS_WriteObject(ctx, &bclen, val,
					     JS_WRITE_OBJ_BYTECODE);

		JS_FreeValue(ctx, val);
		if (bc == NULL) {
			val = JS_EXCEPTION;
		} else {
			val = JS_ReadObject(ctx, bc, bclen,
					    JS_READ_OBJ_BYTECODE);
			js_free(ctx, bc);
			if (!JS_IsException(val))
				val = JS_EvalFunction(ctx, val);
		}
	}
	if (JS_IsException(val)) {
		report_exception(ctx, compile_only ? "COMPILE ERROR"
						   : "EXCEPTION");
		rc = 1;
		goto out;
	}
	if (compile_only) {
		printf("COMPILE OK\n");
		goto out;
	}

	if (drain_jobs(rt) != 0) {
		rc = 1;
		goto out;
	}

	argi++;
	if (argi < argc) {
		size_t chklen;
		char *chk = slurp(argv[argi], &chklen);

		if (chk == NULL) {
			rc = 1;
			goto out;
		}
		val = JS_Eval(ctx, chk, chklen, argv[argi], JS_EVAL_TYPE_GLOBAL);
		if (JS_IsException(val)) {
			report_exception(ctx, "CHECK EXCEPTION");
			rc = 1;
		} else if (drain_jobs(rt) != 0) {
			rc = 1;
		}
		free(chk);
	}

out:
	JS_FreeValue(ctx, val);
	free(src);
	JS_FreeContext(ctx);
	JS_FreeRuntime(rt);
	return rc;
}
