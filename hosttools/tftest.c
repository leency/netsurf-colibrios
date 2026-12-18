/* Host harness for nscss_rewrite_transform().
 *
 * libcss has no `transform`, so the port smuggles a translation through the
 * column-rule-width / column-width carriers and layout_get_translate() reads
 * it back. The rewrite was written against stylesheet text -- rules with
 * selectors and braces -- but the case that matters for a popup library is a
 * *style attribute*, which is a bare declaration list with no braces at all:
 * Popper positions every tippy popup (so every Gitea dropdown, tooltip and the
 * clone panel) by assigning element.style.transform at runtime.
 *
 * Build & run (tcc, customprops.c compiled on its own):
 *   ./build-tftest.sh && ./tftest.exe
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content/handlers/css/customprops.h"

static int checks;
static int failures;

/**
 * Does the rewritten text carry a translation on both axes?
 *
 * The encoded value is NSCSS_TR_BASE + NSCSS_TR_ZERO + offset, so the zero
 * slot is what "no translation" looks like; a real offset is anything else.
 */
static void expect(const char *what, const char *decl,
		int want_x_moved, int want_y_moved)
{
	size_t out_len = 0;
	char *out = nscss_rewrite_transform(decl, strlen(decl), &out_len);
	long xv = -1, yv = -1;
	const char *p;
	int ok;

	checks++;

	if (out == NULL) {
		printf("FAIL  %s\n      rewrite returned NULL (nothing carried)\n",
		       what);
		failures++;
		return;
	}

	p = strstr(out, "column-rule-width:");
	if (p != NULL) {
		xv = strtol(p + strlen("column-rule-width:"), NULL, 10);
	}
	p = strstr(out, "column-width:");
	if (p != NULL) {
		yv = strtol(p + strlen("column-width:"), NULL, 10);
	}

	ok = (xv >= 0 && yv >= 0) &&
	     ((xv != NSCSS_TR_BASE + NSCSS_TR_ZERO) == (want_x_moved != 0)) &&
	     ((yv != NSCSS_TR_BASE + NSCSS_TR_ZERO) == (want_y_moved != 0));

	if (ok) {
		printf("PASS  %s\n", what);
	} else {
		printf("FAIL  %s\n      in:  %s\n      out: %.*s\n"
		       "      x=%ld y=%ld (zero slot is %d)\n",
		       what, decl, (int) out_len, out, xv, yv,
		       NSCSS_TR_BASE + NSCSS_TR_ZERO);
		failures++;
	}

	free(out);
}

/**
 * A declaration the rewrite must leave alone entirely.
 */
static void expect_untouched(const char *what, const char *decl)
{
	size_t out_len = 0;
	char *out = nscss_rewrite_transform(decl, strlen(decl), &out_len);

	checks++;
	if (out == NULL) {
		printf("PASS  %s\n", what);
	} else {
		printf("FAIL  %s\n      in:  %s\n      out: %.*s\n",
		       what, decl, (int) out_len, out);
		failures++;
		free(out);
	}
}

int main(void)
{
	/* The shape the rewrite was written for. */
	expect("stylesheet rule",
	       ".p{position:absolute;transform:translate(10px, 20px)}", 1, 1);

	/* The shape a style attribute has: no selector, no braces. This is
	 * what element.style.transform produces, and what Popper writes. */
	expect("style attribute, bare declaration list",
	       "position:absolute;left:0;top:0;transform:translate(10px, 20px)",
	       1, 1);
	expect("style attribute, transform alone",
	       "transform:translate(10px, 20px)", 1, 1);
	expect("style attribute, transform first with a trailing semicolon",
	       "transform:translate(10px, 20px);position:absolute;", 1, 1);
	expect("style attribute, no trailing semicolon on the last decl",
	       "left:0;top:0;transform:translate3d(10px, 20px, 0)", 1, 1);

	/* Popper's own output, verbatim: it pins the popup and moves it. */
	expect("popper output",
	       "position: absolute; left: 0px; top: 0px; margin: 0px; "
	       "transform: translate(1075px, 300px);", 1, 1);

	/* One axis only. */
	expect("translateX only", "transform:translateX(40px)", 1, 0);
	expect("translateY only", "transform:translateY(40px)", 0, 1);

	/* A transform with no translation still needs its zero carriers, so
	 * that it cancels a translation from a less specific rule. */
	expect("rotate only carries zeros", "transform:rotate(45deg)", 0, 0);
	expect("none carries zeros", "transform:none", 0, 0);

	/* text-transform must not be mistaken for transform. */
	expect_untouched("text-transform is not transform",
			 "text-transform:uppercase");

	printf("\n%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
