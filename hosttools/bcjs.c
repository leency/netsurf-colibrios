/* Dump the final bytecode QuickJS compiles a snippet to. One-off, for
 * reading what a construct actually costs. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

void nsk_log(const char *msg);
void nsk_log(const char *msg) { (void) msg; }

int main(int argc, char **argv)
{
	JSRuntime *rt;
	JSContext *ctx;
	JSValue v;
	FILE *f;
	char *buf;
	long n;
	int module = 0;

	/* -m compiles as a MODULE: a modern bundle starts with `import{...}`
	 * and will not parse as a script, so without this the dumper cannot
	 * be pointed at real-world code. */
	if (argc >= 3 && strcmp(argv[1], "-m") == 0) {
		module = 1;
		argv++;
		argc--;
	}
	if (argc < 2) { fprintf(stderr, "usage: bcjs [-m] <file.js>\n"); return 2; }
	f = fopen(argv[1], "rb");
	if (!f) { perror(argv[1]); return 2; }
	fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
	buf = malloc(n + 1);
	if (fread(buf, 1, n, f) != (size_t) n) { perror("read"); return 2; }
	buf[n] = 0;
	fclose(f);

	rt = JS_NewRuntime();
	JS_SetDumpFlags(rt, JS_DUMP_BYTECODE_FINAL);
	ctx = JS_NewContext(rt);
	v = JS_Eval(ctx, buf, n, argv[1],
		    (module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL) |
		    JS_EVAL_FLAG_COMPILE_ONLY);
	if (JS_IsException(v)) {
		JSValue e = JS_GetException(ctx);
		const char *s = JS_ToCString(ctx, e);
		fprintf(stderr, "exception: %s\n", s ? s : "?");
		JS_FreeCString(ctx, s);
		JS_FreeValue(ctx, e);
	}
	JS_FreeValue(ctx, v);
	JS_FreeContext(ctx);
	JS_FreeRuntime(rt);
	return 0;
}
