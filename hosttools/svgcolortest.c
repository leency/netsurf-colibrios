/* Host harness: does libsvgtiny reduce a functional CSS colour in a `fill`
 * attribute to the literal behind it?
 *
 * redhat.com's header logo is a data: SVG whose hat is
 * `fill="var(--rh-color-brand-red, #ee0000)"` and whose wordmark is
 * `fill="light-dark(#151515, #ffffff)"`. Neither parsed, so both shapes kept
 * the colour they inherited and the whole logo came out one flat blue.
 *
 * Only svgtiny_colourfn.c is compiled in -- the rest of libsvgtiny needs a
 * DOM and an XML parser, neither of which the host toolchain has.
 *
 * Build & run:
 *   ./build-svgcolortest.sh && ./svgcolortest.exe
 */
#include <stdio.h>
#include <string.h>

#include "svgtiny_colourfn.h"

static int check(const char *in, const char *want)
{
	char buf[128];
	const char *got = svgtiny_unwrap_colour_fn(in, buf, sizeof(buf));
	int ok = strcmp(got, want) == 0;

	printf("%-46s -> %-16s %s\n", in, got, ok ? "ok" : "FAIL");
	if (!ok)
		printf("%50swant %s\n", "", want);
	return !ok;
}

int main(void)
{
	int bad = 0;

	/* The two Red Hat forms. */
	bad |= check("var(--rh-color-brand-red, #ee0000)", "#ee0000");
	bad |= check("light-dark(#151515, #ffffff)", "#151515");

	/* Fallbacks nest, and are not always hex. */
	bad |= check("var(--a, var(--b, rebeccapurple))", "rebeccapurple");
	bad |= check("var(--a,var(--b,#123456))", "#123456");
	bad |= check("var(--a, rgb(10, 20, 30))", "rgb(10, 20, 30)");
	bad |= check("light-dark(var(--fg, #010203), #fff)", "#010203");

	/* No fallback: leave the value alone so the shape keeps whatever it
	 * inherits, rather than inventing a colour. */
	bad |= check("var(--missing)", "var(--missing)");
	bad |= check("var(--missing )", "var(--missing )");

	/* Plain values must pass through untouched. */
	bad |= check("#0066cc", "#0066cc");
	bad |= check("red", "red");
	bad |= check("none", "none");
	bad |= check("url(#SVGID_1_)", "url(#SVGID_1_)");
	bad |= check("rgb(1,2,3)", "rgb(1,2,3)");
	bad |= check("color(display-p3 0.8 0.5 0.2)",
			"color(display-p3 0.8 0.5 0.2)");

	/* Malformed input must not run away. */
	bad |= check("var(", "var(");
	bad |= check("light-dark(,)", "light-dark(,)");
	bad |= check("", "");

	printf("\n%s\n", bad ? "FAILURES" : "all ok");
	return bad;
}
