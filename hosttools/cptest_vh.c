/* Host harness: run the customprops rewrite pipeline (as html/css.c does)
 * over a CSS file and dump the result to stdout. Build with tcc. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long sz;
	if (!f) return NULL;
	fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	*n = fread(b, 1, sz, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

#define STEP(fn) do { \
	size_t nl = 0; \
	char *r = fn(src, len, &nl); \
	if (r != NULL) { free(owned); owned = r; src = r; len = nl; } \
	fprintf(stderr, #fn ": %s (len=%u)\n", r ? "rewrote" : "no-op", (unsigned)len); \
} while (0)

int main(int argc, char **argv)
{
	size_t len;
	char *owned = NULL;
	const char *src;
	char *data = readall(argv[1], &len);
	if (!data) { fprintf(stderr, "read fail\n"); return 1; }
	src = data;

	nscss_customprops_set_viewport_height(atoi(getenv("VH")?getenv("VH"):"0"));
	nscss_customprops_collect(src, len, 997);

	STEP(nscss_unwrap_supports);
	STEP(nscss_rewrite_modern_selectors);
	STEP(nscss_rewrite_selector_compat);
	STEP(nscss_rewrite_aspect_spacers);
	STEP(nscss_resolve_custom_properties);
	STEP(nscss_fold_calc);
	STEP(nscss_rewrite_grid_columns);
	STEP(nscss_rewrite_grid_flex);
	STEP(nscss_rewrite_logical_props);
	STEP(nscss_rewrite_overflow_clip);
	STEP(nscss_rewrite_hidden_idioms);
	STEP(nscss_rewrite_gap);

	fwrite(src, 1, len, stdout);
	return 0;
}
