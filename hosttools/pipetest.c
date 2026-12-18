/* Host harness: run a stylesheet through the WHOLE author-sheet pre-processor
 * pipeline exactly as content/handlers/html/css.c does
 * (html_css_rewrite_sheet_inner), and write the result out. Lets us see what
 * libcss is actually handed -- e.g. whether the @media preludes survive.
 *
 * Build & run:
 *   ./build-pipetest.sh && ./pipetest.exe in.css out.css [viewport_px]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

static char *cur;
static size_t curlen;
static unsigned int scan;

static void take(const char *what, char *r, size_t n)
{
	printf("%-24s %8u -> %8u %s\n", what, (unsigned) curlen,
		(unsigned) (r ? n : curlen), r ? "" : "(no-op)");
	if (r != NULL) {
		free(cur);
		cur = r;
		curlen = n;
	}
	if (getenv("PIPETRACE") != NULL) {
		size_t i;
		int seen = 0;

		for (i = 0; i + 12 <= curlen; i++) {
			if (strncasecmp(cur + i, "@media print", 12) == 0)
				seen++;
		}
		printf("    [trace] @media print blocks now: %d\n", seen);
	}
}

static void step(const char *what, char *(*fn)(const char *, size_t, size_t *))
{
	size_t n = 0;
	take(what, fn(cur, curlen, &n), n);
}

static void step_vw(const char *what,
		char *(*fn)(const char *, size_t, int, size_t *), int vw)
{
	size_t n = 0;
	take(what, fn(cur, curlen, vw, &n), n);
}

static void step_scan(const char *what,
		char *(*fn)(const char *, size_t, unsigned int, size_t *))
{
	size_t n = 0;
	take(what, fn(cur, curlen, scan, &n), n);
}

int main(int argc, char **argv)
{
	FILE *f;
	long sz;
	size_t n;
	int vw = argc > 3 ? atoi(argv[3]) : 997;
	char *src;

	if (argc < 3) {
		fprintf(stderr, "usage: pipetest in.css out.css [vw]\n");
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

	cur = src;
	curlen = n;
	scan = ~0u;	/* run every pass; the gating is tested by scantest */

	nscss_customprops_reset();
	nscss_customprops_collect(cur, curlen, vw);

	/* PIPEOLD=1 keeps prune_media where it used to sit, after the three
	 * flattening passes instead of before them. The reorder is only a
	 * speed change if the two orders write the same bytes, and that is
	 * what a diff of the two outputs over the corpus asserts. */
	if (getenv("PIPEOLD") == NULL)
		step_vw("prune_media",        nscss_prune_media, vw);

	step("drop_shadow_selectors", nscss_drop_shadow_selectors);
	step("unwrap_supports",       nscss_unwrap_supports);
	step_vw("unwrap_container",   nscss_unwrap_container, vw);
	step("flatten_css_nesting",   nscss_flatten_css_nesting);
	step_vw("flatten_nested_media", nscss_flatten_nested_media, vw);
	step_vw("prune_hoisted",      nscss_prune_media, vw);
	step_scan("rewrite_prevar",   nscss_rewrite_prevar);
	/* No custom_properties step: the browser does not run one. The palette
	 * comes from the collect above, as it does from
	 * html_css_new_selection_context() in the browser. PIPEVAR=1 puts it
	 * back, so a diff of the two outputs asserts that the only thing it
	 * fed -- the gradient rewrite's var() stops -- resolves the same
	 * without it. */
	if (getenv("PIPEVAR") != NULL)
		step("custom_properties", nscss_resolve_custom_properties);
	step_scan("rewrite_decls",    nscss_rewrite_decls);

	f = fopen(argv[2], "wb");
	if (f == NULL) {
		perror(argv[2]);
		return 2;
	}
	fwrite(cur, 1, curlen, f);
	fclose(f);
	printf("wrote %s (%u bytes)\n", argv[2], (unsigned) curlen);
	return 0;
}
