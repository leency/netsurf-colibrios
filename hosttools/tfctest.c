/* Host harness: nscss_rewrite_text_fill_color().
 *
 * `-webkit-text-fill-color` is the only place the gradient-text idiom says
 * the text is transparent, and background-clip:text now paints only text that
 * is (nsk_textclip, html/redraw.c). The rewrite has to reach declarations and
 * nothing else: Tailwind writes the same property name INSIDE a selector, as
 * an escaped arbitrary variant, and rewriting there would break the rule.
 *
 * Build & run:
 *   ./build-tfctest.sh && ./tfctest.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "css/customprops.h"

static int fails;

static void check(const char *name, const char *in, const char *want)
{
	size_t nlen = 0;
	char *got = nscss_rewrite_text_fill_color(in, strlen(in), &nlen);
	const char *res = got != NULL ? got : in;
	size_t rlen = got != NULL ? nlen : strlen(in);

	if (rlen != strlen(want) || memcmp(res, want, rlen) != 0) {
		printf("FAIL %s\n  in   [%s]\n  want [%s]\n  got  [%.*s]\n",
				name, in, want, (int) rlen, res);
		fails++;
	} else {
		printf("ok   %s\n", name);
	}

	free(got);
}

int main(void)
{
	/* The idiom this exists for. */
	check("gradient text",
		".g{background:linear-gradient(90deg,#0f0,#00f);"
		"-webkit-background-clip:text;"
		"-webkit-text-fill-color:transparent}",
		".g{background:linear-gradient(90deg,#0f0,#00f);"
		"-webkit-background-clip:text;"
		"color:transparent}");

	/* Unprefixed spelling, and whitespace before the colon. */
	check("unprefixed",
		"a{text-fill-color : red}",
		"a{color : red}");

	/* A selector must be left byte for byte alone: tailwind's
	 * `.[&_input]:autofill:![-webkit-text-fill-color:white]` is on
	 * shopify.com's home page. */
	check("escaped in selector",
		".\\[\\&_input\\]\\:autofill\\:\\!\\[-webkit-text-fill-color\\:white\\]"
		" input:autofill{-webkit-text-fill-color:white!important}",
		".\\[\\&_input\\]\\:autofill\\:\\!\\[-webkit-text-fill-color\\:white\\]"
		" input:autofill{color:white!important}");

	/* Not in property position: part of a value, and part of a longer
	 * property name. */
	check("inside a value",
		"a{content:\"-webkit-text-fill-color:red\"}",
		"a{content:\"-webkit-text-fill-color:red\"}");
	check("no colon follows",
		"a{-webkit-text-fill-color}",
		"a{-webkit-text-fill-color}");

	/* Nothing to do: the pass must return NULL so the caller keeps the
	 * original text (and the sheet cache key with it). */
	check("untouched",
		"a{color:red}",
		"a{color:red}");

	/* A var() fill survives to the var() pass, which runs after. */
	check("var value",
		"a{-webkit-text-fill-color:var(--x)}",
		"a{color:var(--x)}");

	/* Inside a nested block, and after another declaration. */
	check("in @media, second decl",
		"@media(min-width:1px){a{color:#fff;"
		"-webkit-text-fill-color:transparent}}",
		"@media(min-width:1px){a{color:#fff;color:transparent}}");

	/* The pipeline only calls the pass when the one scan of the sheet
	 * armed it, so a token the scan misses is the same as no rewrite. */
	{
		const char *s = "a{-webkit-text-fill-color:transparent}";

		if ((nscss_prescan_sheet(s, strlen(s)) &
				NSCSS_SCAN_TEXTFILL) == 0) {
			printf("FAIL prescan does not arm NSCSS_SCAN_TEXTFILL\n");
			fails++;
		} else {
			printf("ok   prescan arms the pass\n");
		}
	}

	printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
	return fails != 0;
}
