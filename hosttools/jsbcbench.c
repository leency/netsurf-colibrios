/* jsbcbench -- what a bytecode-cache hit is actually worth, per script size.
 *
 * For each .js given: compile it the way duk_pcompile_lstring_filename() does
 * (JS_EVAL_FLAG_COMPILE_ONLY), then serialise and deserialise it the way
 * nsk_jsbc_store()/nsk_jsbc_load() do, and report the three times plus the
 * on-disc size. The question it answers is where the cache stops paying:
 * NSK_JSBC_MIN_SRC is 256 KB and a real page's chunks are 12 KB each.
 *
 * Host-only (mingw). Ratios carry over to the target; absolute times do not.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "quickjs.h"

static double now_ms(void)
{
	static LARGE_INTEGER f;
	LARGE_INTEGER t;

	if (f.QuadPart == 0)
		QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&t);
	return (double) t.QuadPart * 1000.0 / (double) f.QuadPart;
}

static char *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long n;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc((size_t) n + 1);
	if (b == NULL) {
		fclose(f);
		return NULL;
	}
	if (fread(b, 1, (size_t) n, f) != (size_t) n) {
		free(b);
		fclose(f);
		return NULL;
	}
	fclose(f);
	b[n] = '\0';
	*len = (size_t) n;
	return b;
}

/* min over `reps` runs: the machine is noisy, the fastest run is the honest
 * one for a CPU-bound measurement. */
#define REPS 3

int main(int argc, char **argv)
{
	int i, r;
	int strip = 0;
	double tot_src = 0, tot_bc = 0, tot_comp = 0, tot_read = 0;

	if (argc > 1 && strcmp(argv[1], "-s") == 0) {
		strip = 1;
		argv++;
		argc--;
	}

	printf("%-34s %8s %8s %6s %9s %9s %9s %6s\n",
	       "file", "src K", "bc K", "x", "compile", "write", "read",
	       "gain");

	for (i = 1; i < argc; i++) {
		size_t len = 0, bclen = 0;
		char *src = slurp(argv[i], &len);
		double comp = 1e9, wr = 1e9, rd = 1e9;
		const char *base;
		int wflags = JS_WRITE_OBJ_BYTECODE;

		if (src == NULL) {
			fprintf(stderr, "cannot read %s\n", argv[i]);
			continue;
		}
		if (strip)
			wflags |= JS_WRITE_OBJ_STRIP_SOURCE |
				  JS_WRITE_OBJ_STRIP_DEBUG;

		for (r = 0; r < REPS; r++) {
			JSRuntime *rt = JS_NewRuntime();
			JSContext *ctx = JS_NewContext(rt);
			JSValue fn;
			uint8_t *bc;
			double t0, t1, t2, t3;

			t0 = now_ms();
			fn = JS_Eval(ctx, src, len, argv[i],
				     JS_EVAL_TYPE_GLOBAL |
				     JS_EVAL_FLAG_COMPILE_ONLY);
			t1 = now_ms();
			if (JS_IsException(fn)) {
				JSValue e = JS_GetException(ctx);
				const char *s = JS_ToCString(ctx, e);

				fprintf(stderr, "%s: %s\n", argv[i],
					s ? s : "compile failed");
				JS_FreeCString(ctx, s);
				JS_FreeValue(ctx, e);
				JS_FreeContext(ctx);
				JS_FreeRuntime(rt);
				break;
			}
			bc = JS_WriteObject(ctx, &bclen, fn, wflags);
			t2 = now_ms();
			if (bc == NULL) {
				fprintf(stderr, "%s: not serialisable\n",
					argv[i]);
				JS_FreeValue(ctx, fn);
				JS_FreeContext(ctx);
				JS_FreeRuntime(rt);
				break;
			}
			JS_FreeValue(ctx, fn);
			{
				JSValue v;

				t2 = now_ms();
				v = JS_ReadObject(ctx, bc, bclen,
						  JS_READ_OBJ_BYTECODE);
				t3 = now_ms();
				if (JS_IsException(v)) {
					fprintf(stderr, "%s: read failed\n",
						argv[i]);
					JS_FreeValue(ctx, JS_GetException(ctx));
				}
				JS_FreeValue(ctx, v);
			}
			if (t1 - t0 < comp)
				comp = t1 - t0;
			if (t2 - t1 < wr)
				wr = t2 - t1;
			if (t3 - t2 < rd)
				rd = t3 - t2;
			js_free_rt(rt, bc);
			JS_FreeContext(ctx);
			JS_FreeRuntime(rt);
		}
		if (comp > 1e8) {
			free(src);
			continue;
		}

		base = strrchr(argv[i], '/');
		base = base ? base + 1 : argv[i];
		printf("%-34.34s %8.1f %8.1f %6.2f %9.2f %9.2f %9.2f %5.1fx\n",
		       base, len / 1024.0, bclen / 1024.0,
		       (double) bclen / (double) len,
		       comp, wr, rd, rd > 0 ? comp / rd : 0.0);

		tot_src += len;
		tot_bc += bclen;
		tot_comp += comp;
		tot_read += rd;
		free(src);
	}

	if (tot_src > 0) {
		printf("%-34s %8.1f %8.1f %6.2f %9.2f %9s %9.2f %5.1fx\n",
		       "TOTAL", tot_src / 1024.0, tot_bc / 1024.0,
		       tot_bc / tot_src, tot_comp, "-", tot_read,
		       tot_read > 0 ? tot_comp / tot_read : 0.0);
	}
	return 0;
}
