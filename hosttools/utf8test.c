/* Host harness for nsk_utf8_sanitise() -- the C half of TextDecoder.
 *
 * __nsUtf8Decode() hands well-formed input straight to the engine and only
 * rewrites what the encoding standard rejects, so the whole of its
 * correctness lives in nsk_utf8_sanitise(). That function is sliced out of
 * Window.bnd by build-utf8test.sh, so this exercises the shipped source
 * rather than a copy that can drift.
 *
 * utf8vec.txt is `input-bytes expected-output` in hex, generated from Node's
 * WHATWG decoder: 39 hand-picked shapes (overlongs, surrogates, > U+10FFFF,
 * truncations, stray continuations) plus 1200 fuzz cases.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "utf8_extract.inc"

#define MAXBYTES 4096

static int unhex(const char *s, unsigned char *out, size_t cap, size_t *len)
{
	size_t n = 0;

	if (s[0] == '-' && s[1] == '\0') {	/* the empty byte string */
		*len = 0;
		return 0;
	}
	while (*s != '\0' && *s != '\n' && *s != '\r') {
		unsigned int v;

		if (n >= cap || sscanf(s, "%2x", &v) != 1)
			return -1;
		out[n++] = (unsigned char) v;
		s += 2;
	}
	*len = n;
	return 0;
}

static void tohex(const unsigned char *b, size_t n, char *out)
{
	size_t i;

	for (i = 0; i < n; i++)
		sprintf(out + i * 2, "%02x", b[i]);
	out[n * 2] = '\0';
}

int main(int argc, char **argv)
{
	const char *path = (argc > 1) ? argv[1] : "utf8vec.txt";
	FILE *f = fopen(path, "r");
	char line[MAXBYTES * 2 + 64];
	unsigned long cases = 0, fails = 0;

	if (f == NULL) {
		fprintf(stderr, "utf8test: cannot open %s\n", path);
		return 2;
	}

	while (fgets(line, sizeof(line), f) != NULL) {
		char inhex[MAXBYTES * 2 + 4], exphex[MAXBYTES * 6 + 4];
		unsigned char in[MAXBYTES], exp[MAXBYTES * 3];
		unsigned char *got;
		char gothex[MAXBYTES * 6 + 4];
		size_t inlen = 0, explen = 0, need, bad = 0;

		if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
			continue;
		if (sscanf(line, "%s %s", inhex, exphex) != 2)
			continue;
		if (unhex(inhex, in, sizeof(in), &inlen) != 0 ||
		    unhex(exphex, exp, sizeof(exp), &explen) != 0) {
			fprintf(stderr, "utf8test: bad vector: %s", line);
			return 2;
		}

		cases++;

		/* Measuring pass, then the writing pass -- exactly how the
		 * binding uses it, so a disagreement between the two shows up
		 * here as a wrong length. */
		need = nsk_utf8_sanitise(in, inlen, NULL, &bad);
		if (need != explen) {
			fails++;
			fprintf(stderr, "LEN  in=%s want=%u got=%u\n",
				inhex, (unsigned) explen, (unsigned) need);
			continue;
		}
		/* bad == 0 is what makes the binding skip the copy entirely,
		 * so it has to mean "the input already IS the output". */
		if (bad == 0 && (inlen != explen ||
				 (inlen != 0 && memcmp(in, exp, inlen) != 0))) {
			fails++;
			fprintf(stderr, "FAST in=%s claimed well-formed but "
				"differs from want=%s\n", inhex, exphex);
			continue;
		}

		got = malloc(need + 1);
		if (got == NULL)
			return 2;
		(void) nsk_utf8_sanitise(in, inlen, got, NULL);
		if (need != 0 && memcmp(got, exp, need) != 0) {
			fails++;
			tohex(got, need, gothex);
			fprintf(stderr, "OUT  in=%s want=%s got=%s\n",
				inhex, exphex, gothex);
		}
		free(got);
	}
	fclose(f);

	printf("utf8test: %lu cases, %lu failures\n", cases, fails);
	return fails == 0 ? 0 : 1;
}
