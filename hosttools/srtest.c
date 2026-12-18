/* Host harness: the "visually hidden" rewrite and its counterpart.
 *
 * nscss_rewrite_hidden_idioms() appends `display:none` to the sr-only idiom,
 * because the port lays absolute boxes out in flow and implements neither
 * `clip` nor `clip-path`, so the label would otherwise reserve real width.
 * That synthetic declaration has to be undone again by the rule that un-hides
 * the element -- Tailwind's `.not-sr-only`, which resets clip/size/position/
 * overflow but never `display` (a real browser never needed it to).
 *
 * shopify.com with JS off is the case that found this: `@media (scripting:
 * none)` switches on `.js-disabled\:not-sr-only` to reveal the static
 * `<h1>Be the next AI all-star</h1>`, and it stayed invisible.
 *
 *   ./build-srtest.sh && ./srtest.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content/handlers/css/customprops.h"

static int fails;

/* \a want == NULL means "the pass must decline to rewrite". */
static void chk(const char *what, const char *sheet, const char *want)
{
	size_t outlen = 0;
	char *got = nscss_rewrite_hidden_idioms(sheet, strlen(sheet), &outlen);
	int ok = want == NULL ? (got == NULL) :
			(got != NULL && strcmp(got, want) == 0);

	printf("%-36s %s\n", what, ok ? "ok" : "FAIL");
	if (!ok) {
		printf("    got:  %s\n", got ? got : "(NO-OP)");
		printf("    want: %s\n", want ? want : "(NO-OP)");
		fails++;
	}
	free(got);
}

/* The same sheet through the FUSED walk, which is what actually ships:
 * nscss_rewrite_hidden_idioms() has a twin inside nscss_rewrite_decls()
 * (cp_close_hidden), and only the standalone one was updated the first time
 * round -- every host check passed while the device rendered the old way. */
static void chk_fused(const char *what, const char *sheet, const char *want)
{
	size_t outlen = 0;
	unsigned int scan = nscss_prescan_sheet(sheet, strlen(sheet));
	char *got = nscss_rewrite_decls(sheet, strlen(sheet), scan, &outlen);
	int ok = want == NULL ? (got == NULL) :
			(got != NULL && strcmp(got, want) == 0);

	printf("%-36s %s\n", what, ok ? "ok" : "FAIL");
	if (!ok) {
		printf("    got:  %s\n", got ? got : "(NO-OP)");
		printf("    want: %s\n", want ? want : "(NO-OP)");
		fails++;
	}
	free(got);
}

/* Tailwind v4's two utilities, verbatim. */
#define SR "clip-path:inset(50%);white-space:nowrap;border-width:0;width:1px;" \
	   "height:1px;margin:-1px;padding:0;position:absolute;overflow:hidden"
#define NOTSR "clip-path:none;white-space:normal;width:auto;height:auto;" \
	      "margin:0;padding:0;position:static;overflow:visible"

int main(void)
{
	chk("sr-only gets display:none",
	    ".sr-only{" SR "}",
	    ".sr-only{" SR ";display:none}");

	chk("not-sr-only gets display:revert",
	    ".not-sr-only{" NOTSR "}",
	    ".not-sr-only{" NOTSR ";display:revert}");

	/* The pair as a sheet serves them: the reset comes later, so at equal
	 * specificity it is the one that wins. */
	chk("the pair, in cascade order",
	    ".sr-only{" SR "}.js-disabled\\:not-sr-only{" NOTSR "}",
	    ".sr-only{" SR ";display:none}"
	    ".js-disabled\\:not-sr-only{" NOTSR ";display:revert}");

	/* The legacy spelling of both. */
	chk("clip:rect + clip:auto pair",
	    ".a{position:absolute;clip:rect(0,0,0,0);width:1px;height:1px}"
	    ".b{position:static;clip:auto;width:auto;height:auto;"
	    "overflow:visible}",
	    ".a{position:absolute;clip:rect(0,0,0,0);width:1px;height:1px"
	    ";display:none}"
	    ".b{position:static;clip:auto;width:auto;height:auto;"
	    "overflow:visible;display:revert}");

	/* Near misses: a plain reset is not the counterpart, or every page
	 * with `overflow:visible` on a static box would be handed a display. */
	chk("static+visible alone is not it",
	    ".a{position:static;overflow:visible}",
	    NULL);
	chk("no clip reset is not it",
	    ".a{position:static;overflow:visible;width:auto;height:auto}",
	    NULL);
	chk("still positioned is not it",
	    ".a{clip-path:none;position:absolute;overflow:visible;"
	    "width:auto;height:auto}",
	    NULL);

	chk_fused("fused: sr-only",
	    ".sr-only{" SR "}",
	    ".sr-only{" SR ";display:none}");
	chk_fused("fused: not-sr-only",
	    ".not-sr-only{" NOTSR "}",
	    ".not-sr-only{" NOTSR ";display:revert}");
	chk_fused("fused: the pair",
	    ".sr-only{" SR "}.js-disabled\\:not-sr-only{" NOTSR "}",
	    ".sr-only{" SR ";display:none}"
	    ".js-disabled\\:not-sr-only{" NOTSR ";display:revert}");
	chk_fused("fused: static+visible alone is not it",
	    ".a{position:static;overflow:visible}",
	    NULL);

	printf("\n%s\n", fails ? "FAILURES" : "all ok");
	return fails ? 1 : 0;
}
