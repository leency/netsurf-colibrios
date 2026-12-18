/* Host harness: print what nscss_rewrite_aspect_spacers() makes of a sheet. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content/handlers/css/customprops.h"

static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long sz;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc((size_t) sz + 1);
	if (b == NULL) { fclose(f); return NULL; }
	*n = fread(b, 1, (size_t) sz, f);
	b[*n] = '\0';
	fclose(f);
	return b;
}

int main(int argc, char **argv)
{
	size_t n = 0, out = 0;
	char *src, *res;

	if (argc < 2) { fprintf(stderr, "usage: asdump <file.css>\n"); return 2; }
	src = readall(argv[1], &n);
	if (src == NULL) { perror(argv[1]); return 1; }

	res = nscss_rewrite_aspect_spacers(src, n, &out);
	if (res == NULL) {
		printf("(unchanged)\n");
		return 0;
	}
	fwrite(res, 1, out, stdout);
	return 0;
}
