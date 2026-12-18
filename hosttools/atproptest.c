/* Host harness: @property initial-value fallbacks, and the `translate:`
 * carrier's component split.
 *
 * Build & run with tcc:
 *   tcc -Ishimh -I../netsurf-all-3.11/netsurf -o atproptest.exe atproptest.c \
 *       ../netsurf-all-3.11/netsurf/content/handlers/css/customprops.c \
 *       scopestub.c
 *   ./atproptest.exe [sheet.css]
 *
 * Tailwind v4 declares nothing for --tw-content / --tw-border-style /
 * --tw-translate-x: their only value is the one @property registers, so a
 * regression here silently removes every ::before, every border and every
 * translate on a Tailwind site rather than breaking anything visibly.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libcss/errors.h>

#include "content/handlers/css/customprops.h"

static int fails;

/* Stand in for libcss, which this harness does not link: record the names the
 * `inherits: false` descriptor registers so they can be asserted on. The real
 * one is in libcss/src/customprop.c; what it does with a name is envtest's
 * business, what gets handed over is this one's. */
static char noninh[16][64];
static int noninh_n;

css_error css_custom_property_set_non_inheriting(const char *name, size_t len)
{
	if (noninh_n < 16 && len < 64) {
		memcpy(noninh[noninh_n], name, len);
		noninh[noninh_n++][len] = 0;
	}

	return CSS_OK;
}

void css_custom_property_non_inheriting_reset(void)
{
	noninh_n = 0;
}

/* Assert the registry holds exactly  want, in order. */
static void chk_noninh(const char *what, const char *want)
{
	char got[512];
	int i;
	size_t n = 0;

	got[0] = 0;
	for (i = 0; i < noninh_n; i++)
		n += (size_t) snprintf(got + n, sizeof(got) - n, "%s%s",
				i ? " " : "", noninh[i]);

	printf("%-28s %s
", what, strcmp(got, want) == 0 ? "ok" : "FAIL");
	if (strcmp(got, want) != 0) {
		printf("    got:  %s
", got);
		printf("    want: %s
", want);
		fails++;
	}
}

static void chk(const char *what, const char *in, const char *want)
{
	size_t n = 0;
	char *got = nscss_rewrite_at_property(in, strlen(in), &n);
	const char *g = got ? got : "(NO-OP)";

	printf("%-28s %s\n", what, strcmp(g, want) == 0 ? "ok" : "FAIL");
	if (strcmp(g, want) != 0) {
		printf("    got:  %s\n", g);
		printf("    want: %s\n", want);
		fails++;
	}
	free(got);
}

int main(void)
{
	/* The registry accumulates, so order matters: each case below may see
	 * what the ones before it registered. */

	chk("no @property at all",
	    ".a{color:var(--x)}",
	    "(NO-OP)");

	chk("registers and fills",
	    "@property --tw-content{syntax:\"*\";inherits:false;"
	    "initial-value:\"\"}"
	    ".a:before{content:var(--tw-content)}",
	    "@property --tw-content{syntax:\"*\";inherits:false;"
	    "initial-value:\"\"}"
	    ".a:before{content:var(--tw-content,\"\")}");

	/* Tailwind emits the @property blocks at the END of the sheet. */
	chk("use before declaration",
	    ".b{border-style:var(--tw-border-style)}"
	    "@property --tw-border-style{syntax:\"*\";inherits:false;"
	    "initial-value:solid}",
	    ".b{border-style:var(--tw-border-style,solid)}"
	    "@property --tw-border-style{syntax:\"*\";inherits:false;"
	    "initial-value:solid}");

	chk("author fallback kept",
	    ".c{content:var(--tw-content, \"x\")}",
	    "(NO-OP)");

	chk("no initial-value, no fill",
	    "@property --tw-font-weight{syntax:\"*\";inherits:false}"
	    ".d{font-weight:var(--tw-font-weight)}",
	    "(NO-OP)");

	/* Registration is not only about the initial value: `inherits: false`
	 * is what stops `--tw-leading: 0` on a wrapper collapsing the
	 * line-height of everything inside it. Both descriptors above carry
	 * it, and the one with no initial-value -- which fills in no fallback
	 * at all -- must still be handed over. */
	chk_noninh("inherits:false collected",
	    "--tw-content --tw-border-style --tw-font-weight");

	chk("unregistered name untouched",
	    ".e{color:var(--brand)}",
	    "(NO-OP)");

	chk("registry spans sheets",
	    ".f:before{content:var(--tw-content)}",
	    ".f:before{content:var(--tw-content,\"\")}");

	/* A var() inside a string is text, not a reference. */
	chk("string body untouched",
	    ".g:before{content:\"var(--tw-content)\"}",
	    "(NO-OP)");

	chk("inherits:true still fills",
	    "@property --brand{syntax:\"<color>\";inherits:true;"
	    "initial-value:red}"
	    ".i2{color:var(--brand)}",
	    "@property --brand{syntax:\"<color>\";inherits:true;"
	    "initial-value:red}"
	    ".i2{color:var(--brand,red)}");
	chk_noninh("inherits:true not collected",
	    "--tw-content --tw-border-style --tw-font-weight");

	/* Descriptor order is free, and `inherits` may follow the value. */
	chk("inherits after initial-value",
	    "@property --tw-shadow{initial-value:0 0 #0000;syntax:\"*\";"
	    "inherits:false}"
	    ".j2{box-shadow:var(--tw-shadow)}",
	    "@property --tw-shadow{initial-value:0 0 #0000;syntax:\"*\";"
	    "inherits:false}"
	    ".j2{box-shadow:var(--tw-shadow,0 0 #0000)}");
	chk_noninh("inherits read after value",
	    "--tw-content --tw-border-style --tw-font-weight --tw-shadow");

	nscss_atprop_reset();
	chk_noninh("reset clears non-inheriting", "");
	chk("reset clears the registry",
	    ".h:before{content:var(--tw-content)}",
	    "(NO-OP)");

	/* The `translate:`/`scale:`/`rotate:` carriers moved to tltest.c when
	 * they grew a shared custom property; nscss_rewrite_translate() is
	 * asserted there, in both its standalone and fused forms. */

	printf("\n%s\n", fails ? "FAILURES" : "all ok");
	return fails ? 1 : 0;
}
