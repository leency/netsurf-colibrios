/* Host test for nsk_zlib_inflate_into() (content/handlers/javascript/quickjs/
 * nsk_zlib.c), built and driven by gunzipcheck.py.
 *
 * Usage: inflatetest.exe <list>
 *   Each line of <list> is "<raw-deflate-file> <expected-file> <ok>", where
 *   ok is 1 for a stream that must decode to exactly the expected bytes and
 *   0 for one that must be refused. A good stream is also offered a buffer
 *   one byte short, which must be refused too, and the largest is timed.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

bool nsk_zlib_inflate_into(const unsigned char *src, size_t srclen,
		unsigned char *dst, size_t cap, size_t *written);

static int fails;

static unsigned char *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	unsigned char *b;
	long n;

	if (f == NULL) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc((size_t) n + 1);
	if (b != NULL && fread(b, 1, (size_t) n, f) != (size_t) n) {
		free(b);
		b = NULL;
	}
	fclose(f);
	*len = (size_t) n;
	return b;
}

static void check(bool ok, const char *what, const char *path)
{
	if (!ok) {
		printf("FAIL: %s: %s\n", what, path);
		fails++;
	}
}

int main(int argc, char **argv)
{
	char raw[512], exp[512];
	int ok, cases = 0;
	FILE *list;
	unsigned char *big = NULL, *bigexp = NULL;
	size_t biglen = 0, bigexplen = 0;

	if (argc < 2 || (list = fopen(argv[1], "r")) == NULL) {
		fprintf(stderr, "usage: inflatetest.exe <list>\n");
		return 2;
	}
	while (fscanf(list, "%511s %511s %d", raw, exp, &ok) == 3) {
		size_t rl = 0, el = 0, w = 0;
		unsigned char *r = slurp(raw, &rl), *e = slurp(exp, &el);
		unsigned char *out = malloc(el + 1);
		bool got;

		if (r == NULL || e == NULL || out == NULL) {
			check(false, "cannot read vector", raw);
			continue;
		}
		got = nsk_zlib_inflate_into(r, rl, out, el, &w);
		check(got == (ok != 0), ok ? "good stream refused" :
		      "bad stream accepted", raw);
		if (got && ok) {
			check(w == el && memcmp(out, e, el) == 0,
			      "output differs", raw);
			if (el > 0) {
				check(!nsk_zlib_inflate_into(r, rl, out, el - 1, &w),
				      "short buffer accepted", raw);
			}
			if (rl > biglen) {
				free(big);
				free(bigexp);
				big = r;
				biglen = rl;
				bigexp = e;
				bigexplen = el;
				r = e = NULL;
			}
		}
		free(r);
		free(e);
		free(out);
		cases++;
	}
	fclose(list);

	if (big != NULL) {
		unsigned char *out = malloc(bigexplen + 1);
		size_t w = 0;
		clock_t t0 = clock();
		int i;

		for (i = 0; i < 20; i++) {
			(void) nsk_zlib_inflate_into(big, biglen, out,
						     bigexplen, &w);
		}
		printf("INFLATETEST largest %u -> %u bytes, 20x in %ld ms\n",
		       (unsigned) biglen, (unsigned) bigexplen,
		       (long) ((clock() - t0) * 1000 / CLOCKS_PER_SEC));
		free(out);
	}
	printf("INFLATETEST %s cases=%d fails=%d\n",
	       fails ? "FAIL" : "OK", cases, fails);
	return fails ? 1 : 0;
}
