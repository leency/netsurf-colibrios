/* Host harness: Selectors 4 -> 3 rewriting (nscss_rewrite_selector_compat).
 * Build & run with tcc:
 *   tcc -Ishimh -I../netsurf-all-3.11/netsurf -o seltest.exe seltest.c \
 *       ../netsurf-all-3.11/netsurf/content/handlers/css/customprops.c
 *   ./seltest.exe [sheet.css]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

static int fails;

static void chk(const char *in, const char *want)
{
	size_t n = 0;
	char *got = nscss_rewrite_selector_compat(in, strlen(in), &n);
	const char *g = got ? got : in;

	printf("%-52s -> %s%s\n", in, g,
		strcmp(g, want) == 0 ? "" : "   <-- FAIL");
	if (strcmp(g, want) != 0) {
		printf("%-52s    want %s\n", "", want);
		fails++;
	}
	free(got);
}

int main(int argc, char **argv)
{
	/* simple :not() is level 3: libcss handles it, leave alone */
	chk(".x:not(.zz){a:b}", ".x:not(.zz){a:b}");
	chk("a:not([href]){a:b}", "a:not([href]){a:b}");
	/* compound / list / combinator arguments are level 4, and libcss
	 * parses them for real now (hosttools/nottest.c), so they stay. Gitea
	 * writes `.ui.form input:not([type=checkbox],[type=radio])`; dropping
	 * that guard gave the "Remember This Device" checkbox a text field's
	 * padding and border. */
	chk(".x:not(.a.b){a:b}", ".x:not(.a.b){a:b}");
	chk("body:not(.a.b):not(.c.d) .x{a:b}", "body:not(.a.b):not(.c.d) .x{a:b}");
	chk(".x:not(.a,.b){a:b}", ".x:not(.a,.b){a:b}");
	chk(".x:not(.a .b){a:b}", ".x:not(.a .b){a:b}");
	chk(":not(.a.b) .x{a:b}", ":not(.a.b) .x{a:b}");
	chk("input:not([type=checkbox],[type=radio]){a:b}",
		"input:not([type=checkbox],[type=radio]){a:b}");
	chk(".x:not(:is(.a,.b)){a:b}", ".x:not(:is(.a,.b)){a:b}");
	/* ...but a pseudo-class libcss has never heard of still invalidates
	 * the whole selector, and `:not()` is not forgiving about it, so the
	 * guard is stripped rather than the rule lost. */
	chk(".x:not(:xyzzy){a:b}", ".x{a:b}");
	chk(".x:not(.a,:xyzzy){a:b}", ".x{a:b}");
	chk(":not(:xyzzy) .x{a:b}", "* .x{a:b}");
	/* keep one guard, drop the other */
	chk(".x:not(:xyzzy):not(.c){a:b}", ".x:not(.c){a:b}");
	/* UI states libcss answers through node_is_state() are known, so the
	 * guard stays: stripping it turned reddit's "hide the placeholder
	 * while typing" rule into "always hide it" (customprops.c). */
	chk(".x:not(:placeholder-shown){a:b}", ".x:not(:placeholder-shown){a:b}");
	chk(".x:not(.a,:read-only){a:b}", ".x:not(.a,:read-only){a:b}");
	/* :is()/:where()/:matches() used to be expanded into separate
	 * selectors here. libcss matches all three natively now, WITH their
	 * specificity rules, and expanding them destroys exactly that -- so
	 * the pass leaves them alone (see cp_sel_expand_is()). */
	chk(":is(.a,.b) .x{a:b}", ":is(.a,.b) .x{a:b}");
	chk(".x:where(.a,.b){a:b}", ".x:where(.a,.b){a:b}");
	chk("h1:matches(.a,.b) i{a:b}", "h1:matches(.a,.b) i{a:b}");
	chk(".p:is(.a,.b) .q:is(.c,.d){a:b}", ".p:is(.a,.b) .q:is(.c,.d){a:b}");
	/* a variant with a combinator can't be spliced in: leave it */
	chk(".x:is(.a .b){a:b}", ".x:is(.a .b){a:b}");
	/* :has() is not emulated */
	chk(".x:has(.a){a:b}", ".x:has(.a){a:b}");
	/* rules nested in at-rules must be reached too */
	chk("@media screen and (width>=960px){.x:not(:xyzzy){a:b}}",
		"@media screen and (width>=960px){.x{a:b}}");
	/* declaration bodies must not be touched */
	chk(".x:not(:xyzzy){background:url(a:not(b.c))}",
		".x{background:url(a:not(b.c))}");
	/* nothing to do -> no-op (returns NULL, harness prints the input) */
	chk(".x .y{a:b}", ".x .y{a:b}");

	if (argc > 1) {
		FILE *f = fopen(argv[1], "rb");
		char *src, *out;
		long sz;
		size_t n, outlen = 0;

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

		out = nscss_rewrite_selector_compat(src, n, &outlen);
		printf("\n%s: %u -> %u bytes (%s)\n", argv[1], (unsigned) n,
			(unsigned) (out ? outlen : n), out ? "rewrote" : "NO-OP");
		if (out != NULL) {
			const char *p;
			int not_left = 0, is_left = 0, has_left = 0;
			for (p = out; (p = strstr(p, ":not(")) != NULL; p++)
				not_left++;
			for (p = out; (p = strstr(p, ":is(")) != NULL; p++)
				is_left++;
			for (p = out; (p = strstr(p, ":has(")) != NULL; p++)
				has_left++;
			printf("left: :not(=%d  :is(=%d  :has(=%d\n",
				not_left, is_left, has_left);
			/* A second argument names a file to write the
			 * rewritten sheet to, so rulecount.exe can be run
			 * over it: does libcss keep what we now leave in? */
			if (argc > 2) {
				FILE *o = fopen(argv[2], "wb");

				if (o != NULL) {
					fwrite(out, 1, outlen, o);
					fclose(o);
					printf("wrote %s\n", argv[2]);
				}
			}
			free(out);
		}
		free(src);
	}

	printf("\n%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
	return fails != 0;
}
