/* Host harness: `inset` shorthand expansion and -webkit-line-clamp -> max-height.
 * Build & run with tcc:
 *   tcc -Ishimh -I../netsurf-all-3.11/netsurf -o insettest.exe insettest.c \
 *       ../netsurf-all-3.11/netsurf/content/handlers/css/customprops.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

static int fails;

static void chk(char *(*fn)(const char *, size_t, size_t *),
		const char *in, const char *want)
{
	size_t n = 0;
	char *got = fn(in, strlen(in), &n);
	const char *g = got ? got : in;

	printf("%-44s -> %s%s\n", in, g, strcmp(g, want) ? "   <-- FAIL" : "");
	if (strcmp(g, want) != 0) {
		printf("%-44s    want %s\n", "", want);
		fails++;
	}
	free(got);
}

int main(void)
{
	printf("--- inset ---\n");
	chk(nscss_rewrite_inset, "a{position:absolute;inset:0}",
		"a{position:absolute;top:0;right:0;bottom:0;left:0}");
	chk(nscss_rewrite_inset, "a{inset:4px 8px}",
		"a{top:4px;right:8px;bottom:4px;left:8px}");
	chk(nscss_rewrite_inset, "a{inset:1px 2px 3px}",
		"a{top:1px;right:2px;bottom:3px;left:2px}");
	chk(nscss_rewrite_inset, "a{inset:1px 2px 3px 4px}",
		"a{top:1px;right:2px;bottom:3px;left:4px}");
	chk(nscss_rewrite_inset, "a{inset:0 auto auto 50%!important}",
		"a{top:0!important;right:auto!important;"
		"bottom:auto!important;left:50%!important}");
	/* The flow-relative shorthands are libcss's own now (parse/properties/
	 * logical.c), shorthands and longhands alike, so this rewriter must
	 * leave them alone -- rewriting them here would take the cascade's
	 * logical/physical ordering away from the engine that implements it.
	 * `inset` itself stays, being the physical shorthand. */
	chk(nscss_rewrite_inset, "a{inset-block:0}", "a{inset-block:0}");
	chk(nscss_rewrite_inset, "a{inset-inline:2px 4px}",
		"a{inset-inline:2px 4px}");
	chk(nscss_rewrite_inset, "a{inset-inline-start:0}",
		"a{inset-inline-start:0}");
	/* nothing to do */
	chk(nscss_rewrite_inset, "a{top:0}", "a{top:0}");

	/* line-clamp is a real libcss property now (CSS_PROP_LINE_CLAMP);
	 * its selection is covered by artest.c. */

	printf("\n%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
	return fails != 0;
}
