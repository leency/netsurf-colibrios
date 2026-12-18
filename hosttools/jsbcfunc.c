/* jsbcfunc -- what survives a bytecode round trip, and what does not.
 *
 * The cache is content-addressed, so the same bytes reached through two URLs
 * are ONE entry: whatever the compile baked in gets replayed under the other
 * URL. This checks what that is -- Function.prototype.toString, error stacks
 * and their filenames -- with and without the STRIP flags, which are the
 * obvious way to make entries 3x smaller than they are today.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "quickjs.h"

static void show_exception(JSContext *ctx, const char *what)
{
	JSValue e = JS_GetException(ctx);
	const char *m = JS_ToCString(ctx, e);

	printf("%s: %s\n", what, m ? m : "?");
	JS_FreeCString(ctx, m);
	JS_FreeValue(ctx, e);
}

static void run(const char *src, size_t len, int wflags, const char *label)
{
	JSRuntime *rt = JS_NewRuntime();
	JSContext *ctx = JS_NewContext(rt);
	JSValue fn;
	uint8_t *bc;
	size_t bclen = 0;

	printf("--- %s\n", label);

	fn = JS_Eval(ctx, src, len, "http://origin-a/app.js",
		     JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
	if (JS_IsException(fn)) {
		show_exception(ctx, "compile failed");
		goto out;
	}
	bc = JS_WriteObject(ctx, &bclen, fn, JS_WRITE_OBJ_BYTECODE | wflags);
	JS_FreeValue(ctx, fn);
	if (bc == NULL) {
		show_exception(ctx, "write failed");
		goto out;
	}
	printf("bytecode %u bytes for %u of source\n",
	       (unsigned) bclen, (unsigned) len);

	/* A different realm, as a later page load would be. */
	{
		JSRuntime *rt2 = JS_NewRuntime();
		JSContext *c2 = JS_NewContext(rt2);
		JSValue f2 = JS_ReadObject(c2, bc, bclen, JS_READ_OBJ_BYTECODE);

		if (JS_IsException(f2)) {
			show_exception(c2, "read failed");
		} else {
			JSValue v = JS_EvalFunction(c2, f2);

			if (JS_IsException(v)) {
				show_exception(c2, "eval threw");
			} else {
				JSValue g = JS_GetGlobalObject(c2);
				JSValue r = JS_GetPropertyStr(c2, g, "RESULT");
				const char *s = JS_ToCString(c2, r);

				printf("%s\n", s ? s : "(no RESULT)");
				JS_FreeCString(c2, s);
				JS_FreeValue(c2, r);
				JS_FreeValue(c2, g);
			}
			JS_FreeValue(c2, v);
		}
		JS_FreeContext(c2);
		JS_FreeRuntime(rt2);
	}
	js_free_rt(rt, bc);
out:
	JS_FreeContext(ctx);
	JS_FreeRuntime(rt);
	printf("\n");
}

int main(int argc, char **argv)
{
	char *src;
	size_t len;
	FILE *f;
	long n;

	if (argc < 2) {
		fprintf(stderr, "usage: jsbcfunc <probe.js>\n");
		return 1;
	}
	f = fopen(argv[1], "rb");
	if (f == NULL) {
		fprintf(stderr, "cannot read %s\n", argv[1]);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	src = malloc((size_t) n + 1);
	if (src == NULL || fread(src, 1, (size_t) n, f) != (size_t) n) {
		fprintf(stderr, "cannot read %s\n", argv[1]);
		return 1;
	}
	fclose(f);
	src[n] = 0;
	len = (size_t) n;

	run(src, len, 0, "as the port writes it today (source + debug kept)");
	run(src, len, JS_WRITE_OBJ_STRIP_SOURCE, "STRIP_SOURCE");
	run(src, len, JS_WRITE_OBJ_STRIP_SOURCE | JS_WRITE_OBJ_STRIP_DEBUG,
	    "STRIP_SOURCE | STRIP_DEBUG");
	return 0;
}
