/* Host harness: nscss_prune_media on a real sheet at a given viewport.
 *   tcc -Ishimh -I../netsurf-all-3.11/netsurf -o prunetest.exe prunetest.c \
 *       ../netsurf-all-3.11/netsurf/content/handlers/css/customprops.c
 *   ./prunetest.exe <sheet.css> <vw> [marker]
 * Prints size before/after and how many times the marker survives.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

static size_t count_occ(const char *s, size_t n, const char *m)
{
	size_t c = 0, ml = strlen(m);
	const char *p = s, *e = s + n;
	while (p + ml <= e && (p = memchr(p, m[0], (size_t)(e - p))) != NULL) {
		if ((size_t)(e - p) < ml)
			break;
		if (memcmp(p, m, ml) == 0)
			c++;
		p++;
	}
	return c;
}

int main(int argc, char **argv)
{
	FILE *f;
	char *src, *out;
	long sz;
	size_t n, outlen = 0;
	int vw;

	if (argc < 3) {
		fprintf(stderr, "usage: prunetest <sheet.css> <vw> [marker]\n");
		return 2;
	}
	f = fopen(argv[1], "rb");
	if (f == NULL) {
		perror(argv[1]);
		return 2;
	}
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	n = fread(src, 1, sz, f);
	src[n] = 0;
	fclose(f);
	vw = atoi(argv[2]);

	out = nscss_prune_media(src, n, vw, &outlen);
	if (out == NULL) {
		printf("prune: NO-OP (%u bytes)\n", (unsigned) n);
		out = src;
		outlen = n;
	} else {
		printf("prune: %u -> %u bytes\n", (unsigned) n,
				(unsigned) outlen);
	}
	if (argc > 3) {
		printf("marker '%s': %u before, %u after\n", argv[3],
			(unsigned) count_occ(src, n, argv[3]),
			(unsigned) count_occ(out, outlen, argv[3]));
	}
	{
		FILE *o = fopen("prune.out.css", "wb");
		fwrite(out, 1, outlen, o);
		fclose(o);
		printf("wrote prune.out.css\n");
	}
	return 0;
}
