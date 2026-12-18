/* Does a malloc_usable_size that returns 0 wreck QuickJS compile time?
 *
 * ColibriOS is none of __APPLE__/_WIN32/__linux__/__GLIBC__, so the inline
 * js__malloc_usable_size() in cutils.h falls through to "return 0" there. This
 * harness compiles the same source twice on the host -- once with the real
 * _msize, once with a table whose usable_size is stubbed to 0 -- so the guest's
 * accounting can be reproduced and timed without booting ColibriOS.
 *
 * Build: see build-usztest.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <malloc.h>
#include "quickjs.h"

static char *slurp(const char *path, size_t *plen)
{
	FILE *f = fopen(path, "rb");
	char *buf;
	long n;

	if (f == NULL) {
		fprintf(stderr, "usztest: cannot open %s\n", path);
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(n + 1);
	if (buf == NULL || fread(buf, 1, n, f) != (size_t)n) {
		fclose(f);
		free(buf);
		return NULL;
	}
	buf[n] = '\0';
	fclose(f);
	*plen = (size_t)n;
	return buf;
}

static void *h_calloc(void *o, size_t c, size_t s) { (void)o; return calloc(c, s); }
static void *h_malloc(void *o, size_t s) { (void)o; return malloc(s); }
static void h_free(void *o, void *p) { (void)o; free(p); }
static void *h_realloc(void *o, void *p, size_t s) { (void)o; return realloc(p, s); }

static size_t usz_real(const void *p) { return _msize((void *)p); }
static size_t usz_zero(const void *p) { (void)p; return 0; }

static const JSMallocFunctions mf_real = {
	h_calloc, h_malloc, h_free, h_realloc, usz_real
};
static const JSMallocFunctions mf_zero = {
	h_calloc, h_malloc, h_free, h_realloc, usz_zero
};

static double compile_once(const JSMallocFunctions *mf, const char *src,
			   size_t len, const char *name, int *okp)
{
	JSRuntime *rt = JS_NewRuntime2(mf, NULL);
	JSContext *ctx = JS_NewContext(rt);
	clock_t t0, t1;
	JSValue v;

	t0 = clock();
	v = JS_Eval(ctx, src, len, name,
		    JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
	t1 = clock();

	*okp = !JS_IsException(v);
	JS_FreeValue(ctx, v);
	JS_FreeContext(ctx);
	JS_FreeRuntime(rt);

	return (double)(t1 - t0) * 1000.0 / CLOCKS_PER_SEC;
}

int main(int argc, char **argv)
{
	size_t len;
	char *src;
	double ms_real, ms_zero;
	int ok_real, ok_zero;

	if (argc < 2) {
		fprintf(stderr, "usage: usztest <script.js>\n");
		return 2;
	}
	src = slurp(argv[1], &len);
	if (src == NULL)
		return 1;

	ms_real = compile_once(&mf_real, src, len, argv[1], &ok_real);
	ms_zero = compile_once(&mf_zero, src, len, argv[1], &ok_zero);

	printf("%-28s %8u bytes  usable_size=real %9.1f ms (ok=%d)  "
	       "usable_size=0 %9.1f ms (ok=%d)  ratio %.1fx\n",
	       argv[1], (unsigned)len, ms_real, ok_real, ms_zero, ok_zero,
	       ms_real > 0 ? ms_zero / ms_real : 0.0);

	free(src);
	return 0;
}
