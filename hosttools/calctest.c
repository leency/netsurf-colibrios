#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

static int fails;
static void chk(const char *in, const char *want)
{
	size_t n = 0;
	char *got = nscss_fold_calc(in, strlen(in), &n);
	const char *g = got ? got : in;
	printf("%-46s -> %-34s%s\n", in, g, strcmp(g, want) ? "  <-- FAIL" : "");
	if (strcmp(g, want)) { printf("%-46s    want %s\n", "", want); fails++; }
	free(got);
}
int main(void)
{
	/* the carousel case: percentage track less a gutter */
	chk("a{min-width:calc(33.3333% - 8px)}", "a{min-width:33.3333%}");
	chk("a{min-width:calc(20% - 10px)}", "a{min-width:20%}");
	chk("a{min-height:calc(50% - 6px)}", "a{min-height:50%}");
	/* neither min- nor max-: leave alone, rounding a width up can overflow */
	chk("a{width:calc(33.3333% - 8px)}", "a{width:calc(33.3333% - 8px)}");
	/* max-*: the percentage only caps the box against its containing
	 * block, so dropping the subtracted pixels can never overflow --
	 * 100% and a larger gutter are allowed here. Gitea's .ui.container
	 * (width:1280px capped by this max-width) needs it. */
	/* the dropped gutter comes back as padding inside a border-box, so a
	 * centred page container keeps its margin off the window edges */
	chk("a{max-width:calc(50% - 6px)}",
	    "a{max-width:50%;box-sizing:border-box;padding-left:3px;padding-right:3px}");
	chk("a{max-width:calc(100% - 64px)}",
	    "a{max-width:100%;box-sizing:border-box;padding-left:32px;padding-right:32px}");
	/* ...but only on the inline axis: max-height gives no padding */
	chk("a{max-height:calc(100% - 32px)}", "a{max-height:100%}");
	/* the author's own padding/box-sizing wins: no injection at all */
	chk("a{max-width:calc(100% - 64px);padding:0 4px}",
	    "a{max-width:100%;padding:0 4px}");
	chk("a{box-sizing:content-box;max-width:calc(100% - 64px)}",
	    "a{box-sizing:content-box;max-width:100%}");
	/* calc is not the whole value -> nothing spliced in */
	chk("a{max-width:min(calc(100% - 64px),40px)}",
	    "a{max-width:min(100%,40px)}");
	/* beyond a plausible gutter even for max-*: left alone */
	chk("a{max-width:calc(100% - 300px)}", "a{max-width:calc(100% - 300px)}");
	/* a real subtraction, not a gutter */
	chk("a{min-width:calc(100% - 300px)}", "a{min-width:calc(100% - 300px)}");
	chk("a{min-width:calc(90% - 64px)}", "a{min-width:calc(90% - 64px)}");
	/* min-* still refuses 100% (a too-large min-width does overflow) */
	chk("a{min-width:calc(100% - 8px)}", "a{min-width:calc(100% - 8px)}");
	/* same-unit folding still works */
	chk("a{width:calc(16px + 8px)}", "a{width:24px}");
	/* rem normalises to px (1rem = 16px): BBC's nav bar height, which
	 * otherwise fails to fold and collapses the menu to text height */
	chk("a{height:calc(4rem - 8px)}", "a{height:56px}");
	chk("a{height:calc(3.375rem - 4px)}", "a{height:50px}");
	chk("a{width:calc(2rem + 1rem)}", "a{width:48px}");
	/* em stays element-relative: not resolvable, left alone */
	chk("a{width:calc(2em - 4px)}", "a{width:calc(2em - 4px)}");
	printf("\n%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
	return fails != 0;
}
