/* Host harness: CSS Nesting flattening (nscss_flatten_css_nesting).
 * Build & run with tcc:
 *   ./tcc/tcc.exe -Ishimh -I../netsurf-all-3.11/netsurf -o nesttest.exe \
 *       nesttest.c ../netsurf-all-3.11/netsurf/content/handlers/css/customprops.c
 *   ./nesttest.exe [sheet.css]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

static int fails;

static void chk(const char *in, const char *want)
{
	size_t n = 0;
	char *got = nscss_flatten_css_nesting(in, strlen(in), &n);
	const char *g = got ? got : in;

	printf("%-56s -> %s%s\n", in, g,
		strcmp(g, want) == 0 ? "" : "   <-- FAIL");
	if (strcmp(g, want) != 0) {
		printf("%-56s    want %s\n", "", want);
		fails++;
	}
	free(got);
}

int main(int argc, char **argv)
{
	/* nothing nested -> no-op (returns NULL, harness prints the input) */
	chk("a{c:1}", "a{c:1}");
	chk(".x .y{a:b}", ".x .y{a:b}");

	/* `&` is the parent */
	chk("a{c:1;&:hover{c:2}}", "a{c:1;}a:hover{c:2}");
	chk("a{&>b{c:2}}", "a>b{c:2}");
	chk("a{c:1;& b{c:2}}", "a{c:1;}a b{c:2}");
	/* `&` in the middle */
	chk("a{.w &{c:2}}", ".w a{c:2}");

	/* no `&` -> descendant of the parent */
	chk("a{c:1;p{c:2}}", "a{c:1;}a p{c:2}");
	chk("a{[slot='x'] i{c:2}}", "a [slot='x'] i{c:2}");

	/* parent and child selector lists cross-multiply */
	chk("a,b{&:hover{c:1}}", "a:hover,b:hover{c:1}");
	chk("a{h1,h2{c:1}}", "a h1,a h2{c:1}");

	/* declarations after a nested rule are kept (this is what libcss
	 * otherwise throws away) */
	chk("a{c:1;p{c:2}d:3}", "a{c:1;d:3}a p{c:2}");

	/* nesting inside nesting */
	chk("a{p{c:1;&:hover{c:2}}}", "a p{c:1;}a p:hover{c:2}");

	/* a nested at-rule is hoisted with the parent selector inside it */
	chk("a{c:1;@media screen{c:2}}",
		"a{c:1;}@media screen{a{c:2}}");

	/* rules nested in an at-rule are reached */
	chk("@media screen{a{c:1;p{c:2}}}",
		"@media screen{a{c:1;}a p{c:2}}");

	/* keyframe stops are not nested rules: leave @keyframes alone */
	chk("@keyframes k{0%{opacity:0}100%{opacity:1}}",
		"@keyframes k{0%{opacity:0}100%{opacity:1}}");

	/* a braced string in a declaration is not a nested rule */
	chk("a{content:'{'}", "a{content:'{'}");

	/* the shape that started this: redhat.com's no-JS footer */
	chk("rh-footer:not(:defined){display:grid;"
	    "& > *:not(rh-footer-universal){padding-inline:16px;}"
	    "a[slot='logo']{padding-block:32px;}}",
		"rh-footer:not(:defined){display:grid;}"
		"rh-footer:not(:defined) > *:not(rh-footer-universal)"
			"{padding-inline:16px;}"
		"rh-footer:not(:defined) a[slot='logo']{padding-block:32px;}");

	/* A COMMENT in front of an at-rule must not hide it. styled-components
	 * puts a bang-sc marker before every rule, so bbc.com's ~300
	 * single-rule @media blocks arrived with the comment glued to the
	 * prelude; the `@` test missed, they were flattened as nested rules,
	 * and each lost its braces -- 475 selector rules down to 80, front
	 * page unstyled. */
	chk("/*!sc*/@media screen and (max-width: 399px){.c{height:26px;}}",
		"/*!sc*/@media screen and (max-width: 399px){.c{height:26px;}}");
	chk("/*!sc*/\n@media screen{a{c:1;p{c:2}}}",
		"/*!sc*/\n@media screen{a{c:1;}a p{c:2}}");
	/* ...and a comment in front of a real nested rule still flattens */
	chk("/*x*/a{c:1;p{c:2}}", "a{c:1;}a p{c:2}");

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

		out = nscss_flatten_css_nesting(src, n, &outlen);
		printf("\n%s: %u -> %u bytes (%s)\n", argv[1], (unsigned) n,
			(unsigned) (out ? outlen : n), out ? "flattened" :
			"NO-OP");
		if (out != NULL) {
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
