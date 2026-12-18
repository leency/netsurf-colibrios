/* Host probe: is nscss_customprops_collect() idempotent?
 *
 * The sheet pipeline used to collect the palette twice -- once from every
 * sheet's source up front, and again from the rewritten text inside the
 * var() pass. Removing the second collect changed one corpus file's
 * gradients, so the question is whether a repeated collect of the SAME text
 * perturbs the map. Prints the fingerprint and the flags of one name after
 * each collect. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include "content/handlers/css/customprops.h"

int main(int argc, char **argv)
{
	FILE *f;
	long sz;
	size_t n, elen = 0;
	char *src, *e;
	const char *probe = argc > 2 ? argv[2] : "var(--tw-gradient-stops)";
	int pass;

	if (argc < 2) {
		fprintf(stderr, "usage: mapprobe <file.css> [\"var(--x)\"]\n");
		return 2;
	}
	f = fopen(argv[1], "rb");
	if (f == NULL) { perror(argv[1]); return 2; }
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	src = malloc(sz + 1);
	n = fread(src, 1, sz, f);
	src[n] = 0;
	fclose(f);

	nscss_customprops_reset();

	for (pass = 1; pass <= 3; pass++) {
		nscss_customprops_collect(src, n, 997);
		e = nscss_customprops_expand_value(probe, strlen(probe), &elen);
		printf("collect #%d  fp=%016" PRIx64 "  %s -> %.*s\n", pass,
			nscss_customprops_fingerprint(), probe,
			e != NULL ? (int) elen : 11,
			e != NULL ? e : "(unresolved)");
		free(e);
	}

	free(src);
	return 0;
}
